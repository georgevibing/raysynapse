import {execFileSync} from "node:child_process";
import {copyFileSync, existsSync, readdirSync, readFileSync, mkdirSync, writeFileSync} from "node:fs";
import {posix as path} from "node:path";
import {Marked, Renderer} from "marked";
import {brand, data, foot, head, icon, site, repo} from "./layout.mjs";

// The map of the guides. AGENTS.md ("Guides have one shape") says when a row may be added.
// A row is: group, section, id, title, source file, one plain line for the map. The id is the page's
// address under docs/ and never changes. Groups and sections appear in the order given here.
const groups = ["Start", "Features", "Reference", "Examples", "Project", "Engineering record"];
// Not listed in the sidebar. Reached from the engineering record page, from links and from search.
const hiddenGroups = new Set(["Engineering record"]);
const sources = [
  ["Start", "", "start", "Get started", "website/guides/start.md", "What RaySynapse is and the three commands that start a game."],
  ["Start", "", "starter", "Make a game", "examples/starter/README.md", "Create a project, play it, change it and share it."],
  ["Start", "", "agents", "Build with an AI agent", "docs/agents.md", "Let an agent build, run, check and fix the game."],
  ["Start", "", "typescript", "Use it from TypeScript", "docs/typescript.md", "Draw in the browser from TypeScript or JavaScript."],
  ["Start", "", "look", "Make it look good", "docs/look.md", "Ten steps to a picture worth looking at, and eight looks to start from."],
  ["Start", "", "fit", "Is it right for your game?", "docs/fit.md", "What it does well, what it leaves to you and its limits."],
  ["Start", "", "game-api", "Choose a rendering path", "docs/game-api.md", "Four ways to call the renderer and what happens each frame."],
  ["Start", "Add it to your engine", "distribution", "Install with vcpkg or Conan", "docs/distribution.md", "Add the C++ library to a project you already have."],
  ["Start", "Add it to your engine", "conan", "Install with Conan 2", "packaging/conan/README.md", "Build the Conan package from the SDK archive."],
  ["Start", "Add it to your engine", "first-draw", "Draw from an installed package", "examples/installed/README.md", "The smallest program that draws with the installed library."],
  ["Start", "Add it to your engine", "overview", "Build from source", "docs/build.md", "Build the renderer and its examples yourself."],
  ["Start", "Add it to your engine", "integration", "CMake targets and modules", "engine/README.md", "Pick the modules you link and the targets that provide them."],
  ["Start", "", "glossary", "Glossary", "docs/glossary.md", "The words these guides use, in plain terms."],

  ["Features", "", "features", "All features", "docs/features.md", "Every feature with its cost, its limit and where it runs."],
  ["Features", "", "choose", "Turn features on", "docs/choose.md", "The lines to change for each quality tier and option."],
  ["Features", "Light", "sun-shadows", "Sun shadows", "docs/sun-shadows.md", "Soft shadows from the sun across a whole level."],
  ["Features", "Light", "contact-shadows", "Contact shadows", "docs/contact-shadows.md", "Fine shadows of the sun and of lamps where things touch."],
  ["Features", "Light", "ray-traced-shadows", "Ray-traced shadows", "docs/ray-traced-shadows.md", "Exact shadows, on cards that can trace rays."],
  ["Features", "Light", "many-lights", "Many lights", "docs/many-lights.md", "Hundreds of lamps in one scene."],
  ["Features", "Light", "forward", "Distance fog and a flashlight", "docs/forward.md", "Fade the distance and carry a light."],
  ["Features", "Light", "sky", "A picture as the sky", "docs/sky.md", "Clouds, stars or a painted dusk behind the level."],
  ["Features", "Light", "open-sky", "A sky with weather", "docs/open-sky.md", "Sun, moon, clouds and storms that light your level and change."],
  ["Features", "Light", "fog", "Fog and light shafts", "docs/fog.md", "Air you can see, with beams through it."],
  ["Features", "Light", "ambient-occlusion", "Ambient occlusion", "docs/ambient-occlusion.md", "Soft shade where surfaces meet."],
  ["Features", "Light", "body-shade", "Shade under characters", "docs/body-shade.md", "A soft dark patch that keeps feet on the ground."],
  ["Features", "Light", "reflections", "Reflections", "docs/reflections.md", "Wet floors and polished metal that mirror the scene."],
  ["Features", "Light", "indirect-light", "Indirect light", "docs/indirect-light.md", "Light that bounces off walls and floors."],
  ["Features", "Light", "baked-light", "Baked static light", "docs/baked-light.md", "Bounce, sky shade and lamp shadows you work out ahead of time."],
  ["Features", "Light", "local-probes", "Baked room light", "docs/local-probes.md", "Bake the light of a room once and reuse it."],
  ["Features", "Image", "exposure", "Automatic exposure", "docs/exposure.md", "The picture adapts from a dark hall to daylight."],
  ["Features", "Image", "finish", "Bloom and colour", "docs/finish.md", "Glow, tone and the final look of the frame."],
  ["Features", "Image", "outlines", "Outlines around objects", "docs/outlines.md", "Show a character behind a wall, or mark what can be used."],
  ["Features", "Image", "cutaways", "See under roofs", "docs/cutaways.md", "A soft hole keeps a character in sight below a roof."],
  ["Features", "Image", "hdr-display", "HDR screens", "docs/hdr-display.md", "Brighter highlights on screens that can show them."],
  ["Features", "Image", "lighting-motion", "Stable detail in motion", "docs/lighting-motion.md", "Keep thin detail and small lights steady while the camera moves."],
  ["Features", "Image", "optics", "Camera settings", "docs/optics.md", "Lens, exposure and clean edges for a studio camera."],
  ["Features", "Image", "game-optics", "Focus and motion blur", "docs/game-optics.md", "Depth of field and blur for a game camera."],
  ["Features", "Image", "cameras", "Cameras and projection", "docs/cameras.md", "Perspective, orthographic and screen-to-world maths."],
  ["Features", "Image", "display", "Second views, HUD and vsync", "docs/display.md", "Put text, bars and a live second camera over the game."],
  ["Features", "Materials", "meshes", "Meshes and materials", "docs/meshes.md", "Your own geometry, its paint and its textures."],
  ["Features", "Materials", "surfaces", "Glass, cloth and car paint", "docs/surfaces.md", "Bend light, soften cloth, brush metal and lay a clear coat."],
  ["Features", "Materials", "skin", "Skin, wax and marble", "docs/skin.md", "Soften faces and let light through ears."],
  ["Features", "Materials", "eyes", "Eyes", "docs/eyes.md", "Put the iris behind a clear cornea."],
  ["Features", "Materials", "hair", "Hair and fur", "docs/hair.md", "Two highlights, and edges that glow in the sun."],
  ["Features", "Materials", "shaders", "Your own shaders", "docs/shaders.md", "Write surfaces and vertex motion in Slang."],
  ["Features", "Materials", "painted-pictures", "Paint on surfaces", "docs/painted-pictures.md", "Footprints, soot or a fog of war that stays."],
  ["Features", "Materials", "primitives", "Built-in shapes", "docs/primitives.md", "Boxes, spheres and other shapes without a model file."],
  ["Features", "Materials", "paths", "Paths and outlines", "docs/paths.md", "Lines, curves and outlines as geometry."],
  ["Features", "Materials", "import-support", "What imports", "docs/import-support.md", "The model files you can use, and what each one keeps."],
  ["Features", "Characters", "animation-graph", "Animation graph", "docs/animation-graph.md", "Blend clips, change state and place feet."],
  ["Features", "Characters", "playback", "Play an animation", "docs/playback.md", "Play, loop and scrub a clip."],
  ["Features", "Characters", "skinning", "Skinning", "docs/skinning.md", "Deform characters on the CPU or the GPU."],
  ["Features", "Characters", "skin-ranges", "Skinned vertex ranges", "docs/skin-ranges.md", "Skin only the part of a mesh that moves."],
  ["Features", "Characters", "gameplay", "Pick, pool and attach", "docs/gameplay.md", "Find what is under the pointer, reuse objects and attach to bones."],
  ["Features", "Worlds", "levels", "Levels from Blender", "docs/levels.md", "Use Blender as the level editor, with live reload."],
  ["Features", "Worlds", "stage", "Load and spawn models", "docs/stage.md", "Put models in a scene and move them."],
  ["Features", "Worlds", "stage-recovery", "Recover from a bad edit", "docs/stage-recovery.md", "Keep the last good frame when an edit fails."],
  ["Features", "Worlds", "streaming", "Streaming", "docs/streaming.md", "Load and unload parts of a world as the player moves."],
  ["Features", "Worlds", "world", "Large worlds", "engine/world/README.md", "Keep precision far from the origin."],
  ["Features", "Worlds", "terrain", "Terrain", "docs/terrain.md", "Ground from a height map."],
  ["Features", "Worlds", "lod", "Level of detail", "docs/lod.md", "Simpler models in the distance."],
  ["Features", "Worlds", "virtual-geometry", "Virtual geometry", "docs/virtual-geometry.md", "Scanned models and forests with millions of triangles."],
  ["Features", "Worlds", "culling", "Culling", "docs/culling.md", "Skip what stands behind something else or outside the view."],
  ["Features", "Worlds", "weather", "Weather", "docs/weather.md", "Rain, snow, dust and fire as particles you can replay."],
  ["Features", "Worlds", "rain-and-snow", "Rain, snow and wet ground", "docs/rain-and-snow.md", "Weather around the player, wet streets and snow that stays."],
  ["Features", "Effects", "gpu-particles", "GPU particles", "docs/gpu-particles.md", "Large numbers of particles simulated on the GPU."],
  ["Features", "Effects", "particle-batch", "Managed particles", "docs/particle-batch.md", "Particles the pipeline sorts and draws for you."],
  ["Features", "Effects", "fx-runtime", "Emitters", "docs/fx-runtime.md", "Start, stop and place particle effects in a game."],
  ["Features", "Effects", "fx-events", "Contacts and events", "docs/fx-events.md", "React when particles hit something."],
  ["Features", "Effects", "trails", "Trails and ribbons", "docs/trails.md", "Streaks behind moving things."],
  ["Features", "Effects", "fx", "Decals and dust", "docs/fx.md", "Marks on surfaces and dust in the air."],
  ["Features", "Effects", "medium", "Scattering and refraction", "docs/medium.md", "Smoke that scatters light and heat that bends it."],
  ["Features", "Effects", "flow", "Fluid grids", "docs/flow.md", "Move smoke and fire through a grid."],
  ["Features", "Effects", "fields", "Custom pixels and fields", "docs/fields.md", "Shade the camera image or run your own simulation on the GPU."],
  ["Features", "Effects", "volumes", "Fire and smoke", "docs/volumes.md", "Live flames and smoke that light your level."],
  ["Features", "Effects", "pyro", "Fire in your own passes", "docs/pyro.md", "The solver and the shaders of The Last Coal."],
  ["Features", "Game kit", "game-cameras", "Game cameras", "docs/game-cameras.md", "Follow, blend and cut, and stay out of walls."],
  ["Features", "Game kit", "film-shots", "Film shots", "docs/film-shots.md", "Cutscenes with cuts, lenses and focus."],
  ["Features", "Game kit", "text", "Text and fonts", "docs/text.md", "Draw text in any language."],
  ["Features", "Game kit", "input", "Keys, gamepads and touch", "docs/input.md", "Name what the player can do, and hear it from any device."],
  ["Features", "Game kit", "own-controls", "Let players choose controls", "docs/own-controls.md", "Change every key and button, and keep the choice."],
  ["Features", "Game kit", "input-recordings", "Record and replay input", "docs/input-recordings.md", "Repeat a mistake, test a level or run a demo."],
  ["Features", "Game kit", "navigation", "Find the way", "docs/navigation.md", "Let hundreds of people walk around walls and each other."],
  ["Features", "Game kit", "flying", "Fly and swim", "docs/flying.md", "Let birds, drones and fish move through air and water."],
  ["Features", "Game kit", "saving", "Save games and settings", "docs/saving.md", "Keep how far players came and what they chose."],
  ["Features", "Game kit", "physics", "Bodies that fall and collide", "docs/physics.md", "Crates, stacks, doors and levels that are solid."],
  ["Features", "Game kit", "walking", "A character that walks", "docs/walking.md", "Stairs, slopes, lifts, jumps and ladders."],
  ["Features", "Game kit", "ragdolls", "A character that falls", "docs/ragdolls.md", "Flinches, falls, lies still and gets up again."],
  ["Features", "Game kit", "vehicles", "Cars, bikes and tanks", "docs/vehicles.md", "Wheels, engine, gears, tracks and trailers."],
  ["Features", "Game kit", "breaking", "Things that break", "docs/breaking.md", "Walls, windows and vases that fall to pieces where they are hit."],
  ["Features", "Game kit", "floating", "Things that float", "docs/floating.md", "Lakes, rivers, waves, boats and swimmers."],
  ["Features", "Game kit", "physics-saves", "Save the physics and go back", "docs/physics-saves.md", "Checkpoints, rewinds and saved games, exact to the last bit."],
  ["Features", "Game kit", "sound", "Play sounds", "docs/sound.md", "Effects, loops and volume groups on Windows and the web."],
  ["Features", "Game kit", "sound-space", "Place sounds in the world", "docs/sound-space.md", "Hear where a sound is, on speakers and headphones."],
  ["Features", "Game kit", "sound-mix", "Mix music, speech and effects", "docs/sound-mix.md", "Keep speech clear and the game at the right loudness."],
  ["Features", "Game kit", "sound-voices", "Play many sounds at once", "docs/sound-voices.md", "Priorities, limits and sounds that wait in silence."],
  ["Features", "Game kit", "sound-rooms", "Echo and walls", "docs/sound-rooms.md", "Rooms that answer and walls that muffle."],
  ["Features", "Game kit", "music", "Music that follows the game", "docs/music.md", "Change on the beat, add layers and stream long files."],
  ["Features", "Game kit", "sound-feel", "Sounds that feel alive", "docs/sound-feel.md", "Steps that differ and engines that follow a value."],
  ["Features", "Game kit", "sound-tools", "See and fix sounds", "docs/sound-tools.md", "Why a sound is silent, a debug view and live reload."],
  ["Features", "Game kit", "reach", "Quality tiers and touch", "docs/reach.md", "Fit each device and play with fingers."],
  ["Features", "Game kit", "devices", "Devices and browsers", "docs/devices.md", "Where the players run and how to test a device."],
  ["Features", "Game kit", "loading", "Loading", "docs/loading.md", "Load without freezing the frame."],
  ["Features", "Game kit", "picture-layers", "See the layers of a picture", "docs/picture-layers.md", "Colour, roughness, light or shadow maps alone, to find what looks wrong."],
  ["Features", "Game kit", "profiler", "Find what makes a frame slow", "docs/profiler.md", "Times of the game and the graphics card, and why it stuttered."],
  ["Features", "Game kit", "console", "Change the game while it runs", "docs/console.md", "Settings, commands and a log on a line over the picture."],
  ["Features", "Game kit", "graphics-failures", "When the graphics card fails", "docs/graphics-failures.md", "A report in plain words, and mistakes found while you develop."],
  ["Features", "Game kit", "look-back", "Look back in time", "docs/look-back.md", "Replay the debug shapes and values of the last seconds."],
  ["Features", "Game kit", "own-panels", "Your own tool panels", "docs/own-panels.md", "Draw Dear ImGui or your own tools over the picture."],
  ["Features", "Game kit", "frame-capture", "Record a frame for RenderDoc", "docs/frame-capture.md", "Hand one frame to RenderDoc or PIX on Windows."],
  ["Features", "Game kit", "pause-and-inspect", "Pause, step and inspect", "docs/pause-and-inspect.md", "Freeze the game and ask what any object is."],
  ["Features", "Game kit", "measure", "Check if it became slower", "docs/measure.md", "Compare two builds of your game, played in turns."],
  ["Features", "Game kit", "memory", "See what fills the memory", "docs/memory.md", "Every buffer and image by name, and how much is left."],
  ["Features", "Game kit", "frame-stats", "Frame statistics", "docs/frame-stats.md", "Count draws and triangles, and cap the frame rate."],
  ["Features", "Game kit", "debug-draw", "Shapes and words in the world", "docs/debug-draw.md", "See what your game thinks: colliders, ways, ranges and names."],
  ["Features", "Game kit", "draw-tools", "Debug lines and transparency", "docs/draw-tools.md", "Draw helpers and see-through surfaces."],
  ["Features", "Game kit", "pipeline-cache", "Faster starts on Windows", "docs/pipeline-cache.md", "Cache compiled pipelines between runs."],

  ["Reference", "", "api", "API reference", "docs/api/index.md", "Every public type and function, made from the headers."],
  ["Reference", "", "agent-json", "Command output", "docs/agent-json.md", "What each command answers in JSON, input scripts and state files."],
  ["Reference", "", "typescript-recipes", "TypeScript recipes", "docs/typescript-recipes.md", "Short answers with code, from glowing signs to a first-person camera."],
  ["Reference", "", "typescript-api", "TypeScript API", "docs/typescript-api.md", "Every type and option of the npm package."],
  ["Reference", "", "recipes", "Recipes", "docs/recipes/index.md", "Short tasks with code that compiles."],
  ["Reference", "", "errors", "Error codes", "docs/errors.md", "Every error the tools report, with its fix."],
  ["Reference", "", "dev", "Commands", "docs/dev.md", "What ./dev can do."],
  ...["animation","assets","cameras","characters","debug","device","gameplay","host","input","lights","navigation","physics","pipeline","render","save","sound","stage","text","volumes"].map(name =>
    ["Reference", "API by module", "api-" + name, name[0].toUpperCase() + name.slice(1) + " API", "docs/api/" + name + ".md",
     (/^#\s+(.+)$/m.exec(readFileSync("docs/api/" + name + ".md", "utf8"))?.[1].trim() ?? name) + "."]),
  ["Reference", "How each module works", "render", "Frame and scene", "engine/render/README.md", "The render core: turn a scene and a camera into draws."],
  ["Reference", "How each module works", "device", "Drawing on hardware", "engine/device/README.md", "The device layer shared by both players."],
  ["Reference", "How each module works", "d3d12", "Direct3D 12", "engine/device/d3d12/README.md", "The Windows backend."],
  ["Reference", "How each module works", "webgpu", "WebGPU", "engine/device/webgpu/README.md", "The browser backend."],
  ["Reference", "How each module works", "upscale", "Vendor upscaling on Windows", "engine/device/d3d12/upscale/README.md", "An optional adapter for a host that owns the vendor runtime."],
  ["Reference", "How each module works", "assets", "Assets", "engine/assets/README.md", "Compile models and textures for the players."],
  ["Reference", "How each module works", "materials", "Materials", "engine/materials/README.md", "Material data and how glTF maps to it."],
  ["Reference", "How each module works", "animation", "Animation", "engine/animation/README.md", "Rigs, clips and poses."],
  ["Reference", "How each module works", "meter", "Light meter", "engine/sample/README.md", "Measure light in a scene."],
  ["Reference", "How each module works", "kit-check", "Check shaders and text", "examples/kit-check/README.md", "The test host that draws every stock path."],

  ["Examples", "", "examples", "Games and examples", "docs/examples.md", "Everything you can open, with what each one shows."],
  ["Examples", "", "tour", "Tour the demos", "docs/tour.md", "A guided walk through the examples."],
  ["Examples", "Games", "observatory", "Play Meridian", "examples/meridian/README.md", "The showcase that uses only what a new game gets."],
  ["Examples", "Games", "make-meridian", "Build the observatory", "docs/meridian.md", "How Meridian was made, step by step."],
  ["Examples", "Games", "night-shift", "Play Night Shift", "docs/night-shift.md", "A first-person game in a station at night."],
  ["Examples", "Games", "game", "Night Shift source", "examples/game/README.md", "How the game is put together."],
  ["Examples", "Games", "clerk-motion", "Animate the clerk", "examples/game/author/kimodo/README.md", "How the clerk's movement was made."],
  ["Examples", "Games", "station-finishes", "Dress the station", "examples/game/surfaces.md", "The station's materials."],
  ["Examples", "Games", "orbit", "Tidal Relay source", "examples/orbit/README.md", "A top-down arcade game."],
  ["Examples", "Games", "district", "District", "examples/district/README.md", "Many features working together in one level."],
  ["Examples", "Games", "sound-walk", "Sound Walk", "examples/sound-walk/README.md", "A yard to listen to: places, echo, walls and music."],
  ["Examples", "Games", "toy-town", "Toy Town", "examples/toy-town/README.md", "Two hundred wooden people on errands. Get in their way."],
  ["Examples", "Games", "physics-yard", "Physics Yard", "examples/physics-yard/README.md", "A yard to break: walk, swim, drive, fall and wind time back."],
  ["Examples", "Games", "typescript-example", "TypeScript example", "examples/typescript/README.md", "The robot in a small game written in TypeScript."],
  ["Examples", "Games", "crossing", "Signal Crossing", "examples/stage-check/README.md", "Spawn, move and recover models."],
  ["Examples", "Games", "relay", "Relay", "examples/relay/README.md", "A small game on the stock pipeline."],
  ["Examples", "Games", "night-line", "Night Line", "examples/night-line/README.md", "A station made in Blender."],
  ["Examples", "Tools", "viewer", "Model viewer", "examples/model-viewer/README.md", "Look at your own model in the browser."],
  ["Examples", "Tools", "controls", "Viewer controls", "docs/controls.md", "Keys and panels of the viewer."],
  ["Examples", "Tools", "particle-lab", "Particle Lab", "examples/particle-lab/README.md", "Build particle effects by connecting nodes."],
  ["Examples", "Tools", "field-examples", "Field examples", "examples/fields/README.md", "Run a pixel shader, update a grid and read back a force."],
  ["Examples", "Tools", "drawing", "Draw a planet", "docs/drawing.md", "A first scene from built-in shapes."],
  ["Examples", "Tools", "selection", "Light selection example", "examples/light-selection/README.md", "See which lights reach each part of the screen."],
  ["Examples", "World flights", "flights", "Flight controls", "examples/worlds/README.md", "Fly through the worlds and take the controls."],
  ["Examples", "World flights", "choir", "The Drowned Choir", "examples/worlds/choir.md", "A flooded cathedral."],
  ["Examples", "World flights", "heliopause", "Heliopause", "examples/worlds/heliopause.md", "A solar gate in the dunes."],
  ["Examples", "World flights", "meridian", "Blue Meridian", "examples/worlds/meridian.md", "A fjord under an aurora."],
  ["Examples", "World flights", "flats", "Salt Flats", "examples/worlds/flats.md", "A face and a car in changing light."],
  ["Examples", "Fire", "fires", "Fires", "examples/fires/README.md", "Logs, barrels and tyres that burn on the stock pipeline."],
  ["Examples", "Fire", "last-coal", "The Last Coal", "examples/last-coal/README.md", "An experimental fire you can blow on."],
  ["Examples", "Fire", "brazier", "Build the brazier", "examples/last-coal/construction.md", "The model and its materials."],
  ["Examples", "Fire", "fire-surfaces", "Scanned stone and bark", "examples/last-coal/surfaces/README.md", "Where the surfaces come from."],
  ["Examples", "Fire", "fire-audio", "Mix the fire", "examples/last-coal/audio/README.md", "The sound of the fire."],

  ["Project", "", "roadmap", "Roadmap", "docs/roadmap.md", "What works, what is next and what is parked."],
  ["Project", "", "releases", "Releases", "docs/releases.md", "Versions, channels and how to check a download."],
  ["Project", "", "changes", "Changelog", "CHANGELOG.md", "What changed in each release."],
  ["Project", "", "contributing", "Contributing", "CONTRIBUTING.md", "How to report a bug or send a change."],
  ["Project", "", "conduct", "Code of conduct", "CODE_OF_CONDUCT.md", "How we treat each other."],
  ["Project", "", "security", "Report a vulnerability", "SECURITY.md", "Tell us in private about a security problem."],
  ["Project", "", "privacy", "Privacy", "website/guides/privacy.md", "This site does not track you."],
  ["Project", "", "notices", "Credits and licences", "NOTICES.md", "The code, fonts and art this project uses."],
  ["Project", "", "records", "Engineering record", "website/guides/records.md", "Test logs, plans and reviews behind the guides."],

  ["Engineering record", "", "qualification", "Acceptance tests", "docs/qualification.md", "The gates a feature must pass."],
  ["Engineering record", "", "progress", "Test log", "docs/progress.md", "Every measured result, newest first."],
  ["Engineering record", "", "measurements", "Feature measurements", "docs/engineering/measurements.md", ""],
  ["Engineering record", "", "how-it-works", "How the features work", "docs/engineering/how-it-works.md", "The technique behind each feature guide."],
  ["Engineering record", "", "character-shading", "Character and car shading plan", "docs/engineering/character-shading.md", ""],
  ["Engineering record", "", "dense-scenes", "Dense scenes plan", "docs/engineering/dense-scenes.md", ""],
  ["Engineering record", "", "virtual-characters", "Virtual geometry for moving bodies", "docs/engineering/virtual-characters.md", ""],
  ["Engineering record", "", "shadows", "Shadows plan", "docs/engineering/shadows.md", ""],
  ["Engineering record", "", "phase-review", "Phase 1 and 2 review", "docs/engineering/phase-review.md", ""],
  ["Engineering record", "", "temporal-quality", "Temporal detail and memory budgets", "docs/engineering/temporal-quality.md", ""],
  ["Engineering record", "", "temporal-plan", "Temporal reconstruction plan", "docs/engineering/temporal-plan.md", ""],
  ["Engineering record", "", "quality-plan", "Quality presets", "docs/engineering/quality-plan.md", ""],
  ["Engineering record", "", "finish-oracle", "Test colour and bloom", "docs/engineering/finish-oracle.md", ""],
  ["Engineering record", "", "lens-reference", "Offline lens tests", "docs/engineering/lens-reference.md", ""],
  ["Engineering record", "", "import", "Import report", "docs/engineering/import-report.md", ""],
  ["Engineering record", "", "review", "Review captures", "docs/engineering/viewer-review.md", ""],
  ["Engineering record", "", "motion-review", "Compare movement", "docs/engineering/motion-review.md", ""],
  ["Engineering record", "", "game-review", "Check the WebGPU player", "examples/game/review.md", ""],
  ["Engineering record", "", "game-measure", "Measure a shift", "examples/game/measure/README.md", ""],
  ["Engineering record", "", "fire-review", "Compare fire captures", "examples/last-coal/review/README.md", ""],
  ["Engineering record", "", "fire-research", "Fire research and tests", "docs/engineering/last-coal-plan.md", ""],
  // Each recipe is a page of its own. The recipes page lists them, so the sidebar does not.
  ...readdirSync("docs/recipes").filter(file => file.endsWith(".md") && file !== "index.md").sort().map(file =>
    ["Recipes", "", "recipe-" + file.slice(0, -3), "Recipe: " + (/^#\s+(.+)$/m.exec(readFileSync("docs/recipes/" + file, "utf8"))?.[1].trim() ?? file),
     "docs/recipes/" + file, ""]),
];
hiddenGroups.add("Recipes");
groups.push("Recipes");
const clean = value => value.replace(/<[^>]+>/g,"").replaceAll("&amp;", "&").replaceAll("&gt;", ">").replaceAll("&lt;", "<").replaceAll("&quot;", '"').replaceAll("&#39;", "'");
const esc = value => value.replaceAll("&", "&amp;").replaceAll("<", "&lt;").replaceAll(">", "&gt;").replaceAll('"', "&quot;");
const route = id => id ? "docs/"+id+"/" : "docs/";
// The page list other tools read: group, id, title, source, section, summary.
export const pages = sources.map(([group, section, id, label, file, summary]) => [group, id, label, file, section, summary]);
export {groups, hiddenGroups};

function builtRevision() {
 if (existsSync("tools/revision.txt")) {
  const rev = readFileSync("tools/revision.txt", "utf8").trim();
  if (/^[0-9a-f]{7,40}$/i.test(rev)) return rev;
 }
 try {
  const rev = execFileSync("git", ["rev-parse", "HEAD"], {encoding: "utf8", stdio: ["ignore", "pipe", "ignore"]}).trim();
  if (/^[0-9a-f]{7,40}$/i.test(rev)) return rev;
 } catch {}
 return "main";
}

// Split Markdown into alternating prose vs fenced-code segments so multi-line links like
// `[forward\npass](../README.md)` are rewritten and validated as one unit while code blocks stay untouched (m-c).
function splitFencedSegments(markdown) {
 const lines = markdown.replace(/\r\n/g, "\n").split("\n");
 const segments = [];
 let fence = null;
 let buf = [];
 const flush = (code) => {
  if (buf.length) { segments.push({ code, text: buf.join("\n") }); buf = []; }
 };
 for (const line of lines) {
  const fm = /^\s*(`{3,}|~{3,})/.exec(line);
  if (fm) {
   const marker = fm[1][0];
   if (!fence) {
    flush(false);
    fence = { char: marker, len: fm[1].length };
    buf.push(line);
   } else if (fence.char === marker && fm[1].length >= fence.len && /^\s*(?:`{3,}|~{3,})\s*$/.test(line)) {
    buf.push(line);
    flush(true);
    fence = null;
   } else {
    buf.push(line);
   }
   continue;
  }
  buf.push(line);
 }
 flush(Boolean(fence));
 return segments;
}

// Find a CommonMark 6.1 closing backtick string of exact length `len` within `block`.
// Backslash escapes are not processed inside code spans.
function findClosingBackticks(block, from, len) {
 let i = from;
 while (i < block.length) {
  if (block[i] === "`") {
   const start = i;
   while (i < block.length && block[i] === "`") ++i;
   if (i - start === len) return start;
   continue;
  }
  ++i;
 }
 return -1;
}

function findClosingBracket(block, openBracket) {
 let depth = 0;
 let i = openBracket;
 while (i < block.length) {
  const ch = block[i];
  if (ch === "\\" && i + 1 < block.length) { i += 2; continue; }
  if (ch === "`") {
   const start = i;
   while (i < block.length && block[i] === "`") ++i;
   const len = i - start;
   const close = findClosingBackticks(block, i, len);
   if (close >= 0) i = close + len;
   continue;
  }
  if (ch === "[") { ++depth; ++i; continue; }
  if (ch === "]") {
   --depth;
   if (depth === 0) return i;
   ++i;
   continue;
  }
  ++i;
 }
 return -1;
}

function parseLinkDestination(block, openParen) {
 if (block[openParen] !== "(") return null;
 let i = openParen + 1;
 while (i < block.length && (block[i] === " " || block[i] === "\t")) ++i;
 if (i >= block.length || block[i] === "\n") return null;
 const hrefStart = i;
 let hrefEnd = i;
 if (block[i] === "<") {
  ++i;
  while (i < block.length && block[i] !== ">" && block[i] !== "\n") {
   if (block[i] === "\\" && i + 1 < block.length) i += 2;
   else ++i;
  }
  if (i >= block.length || block[i] !== ">") return null;
  hrefEnd = i + 1;
  i = hrefEnd;
 } else {
  let parens = 0;
  while (i < block.length && !/\s/.test(block[i])) {
   if (block[i] === "\\" && i + 1 < block.length) { i += 2; continue; }
   if (block[i] === "(") { ++parens; ++i; continue; }
   if (block[i] === ")") {
    if (parens === 0) break;
    --parens;
    ++i;
    continue;
   }
   ++i;
  }
  hrefEnd = i;
 }
 if (hrefEnd <= hrefStart) return null;
 while (i < block.length && block[i] !== ")" && block[i] !== "\n") {
  if (block[i] === "\\" && i + 1 < block.length) i += 2;
  else ++i;
 }
 if (i >= block.length || block[i] !== ")") return null;
 return { hrefStart, hrefEnd, closeParen: i };
}

// Walk one inline block (a paragraph or one GFM table cell) following CommonMark code spans (m-g):
// an unmatched backtick run is literal text, never hiding subsequent links.
function processInlineBlock(block, rewriteHref, collected) {
 let out = "";
 let i = 0;
 while (i < block.length) {
  const ch = block[i];
  if (ch === "\\" && i + 1 < block.length) {
   if (rewriteHref) out += block.slice(i, i + 2);
   i += 2;
   continue;
  }
  if (ch === "`") {
   const start = i;
   while (i < block.length && block[i] === "`") ++i;
   const len = i - start;
   const close = findClosingBackticks(block, i, len);
   const end = close >= 0 ? close + len : i;
   if (rewriteHref) out += block.slice(start, end);
   i = end;
   continue;
  }
  const bracketPos = ch === "[" ? i : (ch === "!" && block[i + 1] === "[" ? i + 1 : -1);
  if (bracketPos >= 0) {
   const closeBracket = findClosingBracket(block, bracketPos);
   if (closeBracket >= 0 && block[closeBracket + 1] === "(") {
    const dest = parseLinkDestination(block, closeBracket + 1);
    if (dest) {
     const href = block.slice(dest.hrefStart, dest.hrefEnd);
     if (collected) collected.push(href);
     if (rewriteHref) {
      out += block.slice(i, dest.hrefStart) + rewriteHref(href) + block.slice(dest.hrefEnd, dest.closeParen + 1);
     }
     i = dest.closeParen + 1;
     continue;
    }
   }
  }
  if (rewriteHref) out += ch;
  ++i;
 }
 return out;
}

// Split a GFM table row into cells on unescaped `|` while preserving delimiters losslessly.
function splitTableCells(row) {
 const parts = [];
 let start = 0;
 for (let i = 0; i < row.length; ++i) {
  if (row[i] === "\\" && i + 1 < row.length) { ++i; continue; }
  if (row[i] === "|") {
   parts.push({ cell: true, text: row.slice(start, i) });
   parts.push({ cell: false, text: "|" });
   start = i + 1;
  }
 }
 parts.push({ cell: true, text: row.slice(start) });
 return parts;
}

// Split non-fenced prose into paragraphs and GFM table rows so code spans cannot leak across
// blank lines or table cells, while multi-line paragraph links stay intact.
function processProseSegment(text, rewriteHref, collected) {
 const lines = text.split("\n");
 const outLines = [];
 let para = [];
 const flushPara = () => {
  if (!para.length) return;
  const block = para.join("\n");
  para = [];
  const processed = processInlineBlock(block, rewriteHref, collected);
  if (rewriteHref) {
   outLines.push(processed.replace(/^([ \t]{0,3}\[[^\]]+\]:[ \t]*)(\S+)(.*)$/gm,
    (full, prefix, href, rest) => `${prefix}${rewriteHref(href)}${rest}`));
  } else if (collected) {
   for (const refM of block.matchAll(/^[ \t]{0,3}\[[^\]]+\]:[ \t]*(\S+)/gm)) collected.push(refM[1]);
  }
 };
 for (const line of lines) {
  if (/^[ \t]*$/.test(line)) {
   flushPara();
   if (rewriteHref) outLines.push(line);
  } else if (/^[ \t]*\|/.test(line)) {
   flushPara();
   const cells = splitTableCells(line);
   const rebuilt = cells.map((p) => (p.cell ? processInlineBlock(p.text, rewriteHref, collected) : p.text)).join("");
   if (rewriteHref) outLines.push(rebuilt);
  } else {
   para.push(line);
  }
 }
 flushPara();
 return rewriteHref ? outLines.join("\n") : "";
}

// Rewrite Markdown links (including multi-line link labels) outside fenced code blocks and CommonMark code spans.
export function rewriteMarkdownLinks(markdown, rewriteHref) {
 return splitFencedSegments(markdown).map((seg) => (
  seg.code ? seg.text : processProseSegment(seg.text, rewriteHref, null)
 )).join("\n");
}

function makeMarkdownHrefRewriter(source, root, gameFrames, rev) {
 return (href) => {
  if (!href || /^(#|https?:|mailto:|data:)/i.test(href)) return href;
  const cleanRaw = href.replace(/^<|>$/g, "");
  const hashIdx = cleanRaw.indexOf("#");
  const filePart = hashIdx >= 0 ? cleanRaw.slice(0, hashIdx) : cleanRaw;
  const hash = hashIdx >= 0 ? cleanRaw.slice(hashIdx) : "";
  if (!filePart) return cleanRaw;
  const location = path.normalize(path.join(path.dirname(source), filePart)).replace(/^\/+/, "");
  if (gameFrames.has(location)) return root + gameFrames.get(location);
  if (location === "docs/rangefinder.png") return `${repo}/blob/${rev}/${location}`;
  if (/^docs\/(?:api|recipes)\/[^/]+\.md$/.test(location) && existsSync(location)) {
   return root + location + hash;
  }
  const page = pages.find(p => p[3] === location || p[3] === location + "/README.md");
  if (page) return root + route(page[1]) + "index.md" + hash;
  return `${repo}/blob/${rev}/${location}${hash}`;
 };
}

// Fail before writing any page so a partial site is never published.
function checkPages() {
 const problems = [];
 for (const column of [1, 2]) {
  const seen = new Set();
  for (const page of pages) {
   if (seen.has(page[column])) problems.push(`duplicate ${column === 1 ? "page id" : "title"} "${page[column]}" (${page[3]})`);
   seen.add(page[column]);
  }
 }
 for (const [, id, , source] of pages)
  if (!existsSync(source)) problems.push(`missing source ${source} for docs/${id}`);
 if (problems.length)
  throw new Error("Documentation navigation in website/docs.mjs is invalid:\n  " + problems.join("\n  ") +
   "\nAdd the missing files or remove their entries from pages.");
}

const visible = pages.filter(([group]) => !hiddenGroups.has(group));
// Text added to a guide when the site is built, so a list never goes stale.
function appended(id) {
 if (id !== "records") return "";
 return "\n\n" + pages.filter(([group]) => group === "Engineering record").map(([, , label, file, , summary]) =>
  `- [${label}](${path.relative("website/guides", file)})${summary ? ". " + summary : ""}`).join("\n") + "\n";
}

// The chapter list beside every guide. Only the group you are in is open.
function chapters(id, root) {
 const current = pages.find(page => page[1] === id)?.[0];
 let html = `<a class="all" href="${root}docs/" ${id === "" ? 'aria-current="page"' : ""}>All guides</a>`;
 for (const group of groups) {
  if (hiddenGroups.has(group)) continue;
  const rows = pages.filter(page => page[0] === group);
  html += `<details ${group === current || (id === "" && group === "Start") ? "open" : ""}><summary>${group}</summary>` +
   rows.map(([, slug, label, , section], i) => (section && section !== rows[i-1]?.[4] ? `<p>${section}</p>` : "") +
    `<a href="${root}${route(slug)}" ${slug === id ? 'aria-current="page"' : ""}>${label}</a>`).join("") + `</details>`;
 }
 return html;
}

function shell({title, description, root, id, trail, body, toc = [], side = "", jumps = "", name = "Guides", group = ""}) {
 const url = site + route(id);
 // Each guide names its Markdown copy, and says what it is and where it sits.
 const extra = `<link rel="alternate" type="text/markdown" href="index.md" title="This page as Markdown">\n` + data([
  {"@type": "TechArticle", "@id": url + "#page", headline: name, description, url, inLanguage: "en", image: site + "media/share.jpg",
   isPartOf: {"@type": "WebSite", "@id": site + "#site", name: "RaySynapse", url: site}, about: {"@type": "SoftwareSourceCode", "@id": site + "#code", name: "RaySynapse"}},
  {"@type": "BreadcrumbList", itemListElement: [["RaySynapse", site], ["Guides", site + "docs/"], ...(id ? [...(group ? [[group, site + "docs/#" + group.toLowerCase().replaceAll(" ", "-")]] : []), [name, url]] : [])]
    .map(([label, item], i) => ({"@type": "ListItem", position: i + 1, name: label, item}))}]) + "\n";
 return head(title, root, "docs", description, {path: route(id), article: true, extra}) + `
<header class="bar"><button id="nav" aria-expanded="false" aria-label="Guides menu">${icon("menu")}</button>
${brand(root)}<nav aria-label="Site"><a href="${root}docs/">Guides</a><a href="${root}docs/api/">API</a><a href="${root}docs/examples/">Examples</a></nav>
<button id="search">${icon("search")}<span>Search</span><kbd>/</kbd></button>
<a class="github" href="${repo}" aria-label="RaySynapse on GitHub">${icon("git")}<span>GitHub</span></a></header>
<div class="layout"><nav id="chapters" aria-label="Guides">${chapters(id, root)}</nav>
<main id="main">${trail ? `<p class="trail">${trail}</p>` : ""}
<article>${body}</article>${jumps}</main>
<aside>${toc.length ? "<p>On this page</p>" : ""}${toc.map(([a,t,d])=>`<a ${d===3?(id.startsWith("api-")?'class="sub type" ':'class="sub" '):""}href="#${a}">${t}</a>`).join("")}${side}</aside></div>
${foot(root)}
<dialog id="finder" aria-label="Search the guides"><div>${icon("search")}<input type="search" aria-label="Search the guides" placeholder="Search pages and sections" autofocus><button aria-label="Close search">${icon("close")}</button></div><ul></ul></dialog>
<script type="module" src="${root}docs.mjs"></script></body></html>`;
}

// docs/ is the map: every guide in the sidebar, by group and section, with one plain line each.
function map(output) {
 const root = "../";
 let body = `<h1>Guides</h1><p class="lede">Start with a game that runs. Then turn on what your scene needs.</p>`;
 let markdown = "# RaySynapse guides\n\nStart with a game that runs. Then turn on what your scene needs.\n";
 const toc = [];
 for (const group of groups) {
  if (hiddenGroups.has(group)) continue;
  const anchor = group.toLowerCase().replaceAll(" ", "-");
  toc.push([anchor, group]);
  body += `<h2 id="${anchor}">${group}</h2><div class="map">`;
  markdown += `\n## ${group}\n`;
  const rows = pages.filter(page => page[0] === group);
  const sections = [...new Set(rows.map(page => page[4]))];
  for (const section of sections) {
   body += `<section>${section ? `<h3>${section}</h3>` : ""}<ul>` + rows.filter(page => page[4] === section).map(([, slug, label, , , summary]) =>
    `<li><a href="${root}${route(slug)}">${label}</a>${summary ? `<span>${esc(summary)}</span>` : ""}</li>`).join("") + `</ul></section>`;
   markdown += (section ? `\n### ${section}\n\n` : "\n") + rows.filter(page => page[4] === section).map(([, slug, label, , , summary]) =>
    `- [${label}](${slug}/index.md)${summary ? ": " + summary : ""}`).join("\n") + "\n";
  }
  body += `</div>`;
 }
 mkdirSync(output + "/docs", {recursive: true});
 writeFileSync(output + "/docs/index.html", shell({title: "Guides. RaySynapse", root, id: "", toc, body,
  description: "Every RaySynapse guide: start a game, turn on features, look up the API and open the examples."}));
 writeFileSync(output + "/docs/index.md", markdown);
}

export function docs(output) {
 checkPages();
 const rev = builtRevision();
 const gameFrames = new Map([
  ["examples/meridian/windows.png", "media/meridian-d3d12.png"],
  ["examples/meridian/web.png", "media/meridian-webgpu.png"],
  ["docs/indirect-sun-4x.png", "media/indirect-sun-4x.png"],
  ["examples/game/counter.png", "media/night-shift-counter.png"],
  ["examples/game/salute.png", "media/night-shift-salute.png"]
 ]);
 for (const [source, target] of gameFrames) copyFileSync(source, output + "/" + target);
 const index = [], records = [];
 for (const [group,id,name,source,section] of pages) {
  const root = "../../";
  const relative = slug => root + route(slug);
  const hidden = hiddenGroups.has(group);
  const local = href => {
    if (href.startsWith(site)) return root + href.slice(site.length);
    if (!href || /^(#|https?:|mailto:)/.test(href)) return href;
    const [file, hash] = href.split("#");
    const location = path.normalize(path.join(path.dirname(source),file));
    const page = pages.find(p => p[3] === location || p[3] === location + "/README.md");
    if (gameFrames.has(location)) return root + gameFrames.get(location);
    if (location === "docs/rangefinder.png") return root + "media/viewer.webp";
    return (page ? relative(page[1]) : repo + "/blob/" + rev + "/" + location) + (hash ? "#" + hash : "");
  };
  // A picture in a guide is served by this site: an existing web copy, or the repository file itself.
  const picture = href => {
    const location = path.normalize(path.join(path.dirname(source), href.split("#")[0])).replaceAll("\\", "/");
    if (location.startsWith("website/media/")) return root + "media/" + location.slice(14);
    if (location === "examples/last-coal/hearth.png") return root + "media/last-coal.webp";
    if (gameFrames.has(location) || location === "docs/rangefinder.png" || !/\.(?:png|jpe?g|webp|svg|gif)$/.test(location) || !existsSync(location)) return local(href);
    const name = "media/guides/" + location.replaceAll("/", "-");
    mkdirSync(output + "/media/guides", {recursive: true});
    copyFileSync(location, output + "/" + name);
    return root + name;
  };
  const parser = new Marked();
  const toc = [], seen = new Set();
  parser.use({renderer: {
    link(token) { return Renderer.prototype.link.call(this,{...token,href:local(token.href)}); },
    // The site asks no other server for anything, so a badge or a remote picture is left out.
    image(token) { return /^https?:/.test(token.href) && !token.href.startsWith(site) ? "" : Renderer.prototype.image.call(this,{...token,href:picture(token.href)}).replace("<img ", '<img loading="lazy" '); },
    heading({tokens,depth}) {
      const title = this.parser.parseInline(tokens);
      const label = clean(title);
      const slug = label.toLowerCase().replace(/[^a-z0-9 _-]/g,"").replaceAll(" ","-");
      let anchor = slug;
      for(let n=1;seen.has(anchor);n++) anchor=slug+"-"+n;
      seen.add(anchor);
      // An API page lists its types and a feature guide its tasks, so a reader can jump to one.
      if (depth===2 || (depth===3 && (id.startsWith("api-") || group === "Features"))) toc.push([anchor,esc(depth===3 ? label.split(" — ")[0] : label), depth]);
      if (depth<=3) (hidden && group !== "Recipes" ? records : index).push([name,label,route(id)+"#"+anchor]);
      return `<h${depth} id="${anchor}">${title}<a class="hash" aria-label="Link to this section" href="#${anchor}">#</a></h${depth}>`;
    },
    table(token) {return '<div class="table">'+Renderer.prototype.table.call(this,token)+'</div>';},
    code(token) {return `<div class="snippet"><button aria-label="Copy code">${icon("copy")}</button>${Renderer.prototype.code.call(this,token)}</div>`;}
  }});
  const rawMarkdown = readFileSync(source,"utf8") + appended(id);
  const summary = pages.find(page => page[1] === id)[5];
  // A feature guide opens with what the player gets, in the words of the map.
  // A line that only names an old address keeps the address and takes no room.
  const body = parser.parse(rawMarkdown).replace(/<p>((?:\s|<a [^>]*><\/a>)*)<\/p>\n?/g, (all, anchors) => anchors.trim())
   .replace("</h1>", () => "</h1>" + (group === "Features" && summary ? `<p class="lede">${esc(summary)}</p>` : ""));
  const at = visible.findIndex(page => page[1] === id);
  const jump = (other,dir) => other ? `<a href="${relative(other[1])}"><small>${dir}</small>${other[2]}</a>` : '<span></span>';
  const anchor = group.toLowerCase().replaceAll(" ", "-");
  const html = shell({title: name + ". RaySynapse guides", root, id, toc, body, name, group: hidden ? "" : group,
   // The line from the map, or else the page's own first sentence, kept short enough for a search result.
   description: summary || firstSummaryLine(rawMarkdown, "RaySynapse guide: " + name + ".").replace(/[`*_]/g, "").replace(/^(.{0,150})\s.*$/s, (all, start) => all.length > 158 ? start + "…" : all),
   trail: hidden ? `<a href="${root}docs/${group === "Recipes" ? "recipes" : "records"}/">${group}</a>`
     : `<a href="${root}docs/#${anchor}">${group}</a>${section ? " / " + section : ""}`,
   side: `<a class="source" href="${repo}/blob/${rev}/${source}">Source of this page ${icon("external")}</a>`,
   jumps: at < 0 ? "" : `<div class="jumps">${jump(visible[at-1],"Previous")}${jump(visible[at+1],"Next")}</div>`});
  mkdirSync(output+"/"+route(id),{recursive:true});
  writeFileSync(output+"/"+route(id)+"index.html",html);
  // Plain Markdown copy beside every HTML guide with rewritten links that resolve in the built site (I8).
  const rewrittenMd = rewriteMarkdownLinks(rawMarkdown, makeMarkdownHrefRewriter(source, root, gameFrames, rev));
  writeFileSync(output+"/"+route(id)+"index.md", rewrittenMd);
 }
 map(output);
 // Guides come first in a search. Logs and plans follow.
 writeFileSync(output+"/search.json", JSON.stringify([...index, ...records]));
 writeLlmsArtifacts(output, gameFrames, rev);
 console.log("Generated",pages.length,"guides and",index.length + records.length,"search results");
}

function firstSummaryLine(markdown, fallback) {
  const lines = markdown.replace(/\r\n/g, "\n").split("\n");
  let fence = null;
  for (const line of lines) {
    const fm = /^\s*(`{3,}|~{3,})/.exec(line);
    if (fm) {
      const ch = fm[1][0];
      if (!fence) fence = { ch, len: fm[1].length };
      else if (fence.ch === ch && fm[1].length >= fence.len) fence = null;
      continue;
    }
    if (fence) continue;
    const trimmed = line.trim();
    if (!trimmed || trimmed.startsWith("#") || trimmed.startsWith("<!--") || trimmed.startsWith(">") ||
        trimmed.startsWith("Target:") || trimmed.startsWith("Headers:") || trimmed.startsWith("Note:") ||
        trimmed.startsWith("|") || trimmed.startsWith("- ") || trimmed.startsWith("* ") ||
        /^\d+\.\s/.test(trimmed) || trimmed.startsWith("![")) continue;
    const cleaned = trimmed
      .replace(/\[([^\]]+)\]\([^)]+\)/g, "$1")
      .replace(/`([^`]+)`/g, "$1")
      .replace(/\*\*([^*]+)\*\*/g, "$1")
      .replace(/\s+/g, " ")
      .trim();
    if (cleaned.length < 25 || /^Follow\s/i.test(cleaned)) continue;
    return cleaned.length <= 160 ? cleaned : cleaned.slice(0, 157).replace(/\s+\S*$/, "") + "...";
  }
  return fallback;
}

export function writeLlmsArtifacts(output, gameFrames = new Map(), rev = builtRevision()) {
  // Copy API digest and starter recipes Markdown files with rewritten links into out/site/docs/{api,recipes}/.
  for (const dir of ["docs/api", "docs/recipes"]) {
    if (!existsSync(dir)) continue;
    mkdirSync(output + "/" + dir, { recursive: true });
    for (const file of readdirSync(dir)) {
      if (!file.endsWith(".md")) continue;
      const src = dir + "/" + file;
      const raw = readFileSync(src, "utf8");
      const rewritten = rewriteMarkdownLinks(raw, makeMarkdownHrefRewriter(src, "../../", gameFrames, rev));
      writeFileSync(output + "/" + src, rewritten);
    }
  }

  const apiFiles = existsSync("docs/api")
    ? readdirSync("docs/api").filter((f) => f.endsWith(".md") && f !== "index.md").sort()
    : [];
  const recipeFiles = existsSync("docs/recipes")
    ? readdirSync("docs/recipes").filter((f) => f.endsWith(".md") && f !== "index.md").sort()
    : [];

  // llms-full.txt: complete header-generated API digest + all compiled recipes concatenated.
  const fullParts = [
    "# RaySynapse — Complete API Digest and Starter Recipes",
    "",
    "Generated from public C++23 headers and compiled starter recipes. Browser rendering is WebGPU-only.",
    "Read [the starter](docs/starter/index.md), [feature choices](docs/choose/index.md), [tier costs](docs/features/index.md) and [the glossary](docs/glossary/index.md).",
    "",
  ];
  if (existsSync("docs/api/index.md")) {
    fullParts.push(readFileSync("docs/api/index.md", "utf8").trimEnd(), "", "---", "");
  }
  for (const f of apiFiles) {
    fullParts.push(readFileSync("docs/api/" + f, "utf8").trimEnd(), "", "---", "");
  }
  if (existsSync("docs/recipes/index.md")) {
    fullParts.push(readFileSync("docs/recipes/index.md", "utf8").trimEnd(), "", "---", "");
  }
  for (const f of recipeFiles) {
    fullParts.push(readFileSync("docs/recipes/" + f, "utf8").trimEnd(), "", "---", "");
  }
  writeFileSync(output + "/llms-full.txt", fullParts.join("\n") + "\n");

  // llms-typescript.txt: all that somebody needs for a first game in TypeScript, in one short file.
  const short = ["docs/typescript.md", "docs/typescript-recipes.md", "docs/look.md"];
  writeFileSync(output + "/llms-typescript.txt", short.map(file => rewriteMarkdownLinks(readFileSync(file, "utf8"), href => {
    const target = makeMarkdownHrefRewriter(file, "", gameFrames, rev)(href);
    return /^(?:https?:|#|mailto:)/.test(target) ? target : new URL(target, site).href;
  }).trimEnd()).join("\n\n---\n\n") + "\n");

  // llms.txt: llmstxt.org layout (title, one-paragraph summary, core sections, and ## Optional for records).
  const llms = [
    "# RaySynapse",
    "",
    "> RaySynapse draws real-time 3D games: in the browser with WebGPU, and on Windows with Direct3D 12. Use it from TypeScript with the npm package `raysynapse`, or from C++23 to ship one game to both. Every guide has a Markdown copy: put `index.md` behind its address.",
    "",
    "Good to know before you write code: lengths are metres, angles radians, colours linear light and +Y is up. Browsers draw with WebGPU only. Names change between alpha versions, so read the guide of the installed version. An npm install brings its own notes in `node_modules/raysynapse/AGENTS.md`, and a C++ game has them in its own `AGENTS.md`.",
    "",
    "## Start here",
    "- [A game in TypeScript, in one file](llms-typescript.txt): The guide, recipes with code and how to make it look good. Read this first for a browser game.",
    "- [Make it look good](docs/look/index.md): Ten steps and eight looks. For both languages.",
    "- [Make a game in C++](docs/starter/index.md): The starter for Windows and the browser.",
    "- [Build with an AI agent](docs/agents/index.md): The commands that build, play, look and check.",
    "- [Complete C++ API digest and recipes](llms-full.txt): Very large. Every C++ module and compiled recipe in one file.",
  ];
  const cpp = ["", "## API digest", "- [API digest index](docs/api/index.md): Module table, CMake targets, units and lookup commands."];
  for (const f of apiFiles) {
    const id = f.slice(0, -3);
    const md = readFileSync("docs/api/" + f, "utf8");
    const heading = /^#\s+(.+)$/m.exec(md)?.[1]?.trim() ?? id;
    cpp.push(`- [${heading}](docs/api/${f}): Public C++23 API digest for \`${id}\`.`);
  }
  cpp.push("", "## Starter recipes", "- [Starter recipes index](docs/recipes/index.md): Complete list of compiled starter recipes.");
  for (const f of recipeFiles) {
    const id = f.slice(0, -3);
    const md = readFileSync("docs/recipes/" + f, "utf8");
    const heading = /^#\s+(.+)$/m.exec(md)?.[1]?.trim() ?? id;
    const desc = firstSummaryLine(md, heading);
    cpp.push(`- [${heading}](docs/recipes/${f}): ${desc}`);
  }
  const guidesList = [];
  const optionalList = [];
  const referenceList = [];
  for (const [group, id, name, source] of pages) {
    if (id === "api" || id === "recipes" || id.startsWith("api-") || group === "Recipes") continue;
    const mdPath = route(id) + "index.md";
    const desc = pages.find(page => page[1] === id)[5] || firstSummaryLine(readFileSync(source, "utf8"), `${group}: ${name}`);
    const entry = `- [${name}](${mdPath}): ${desc}`;
    if (group === "Engineering record") optionalList.push(entry);
    else if (group === "Reference") referenceList.push(entry);
    else guidesList.push(entry);
  }
  llms.push("", "## Guides", ...guidesList);
  llms.push("", "## Reference", ...referenceList, ...cpp);
  llms.push("", "## Optional", ...optionalList);
  writeFileSync(output + "/llms.txt", llms.join("\n") + "\n");
}

export function collectMarkdownLinks(markdown) {
  const hrefs = [];
  for (const seg of splitFencedSegments(markdown)) {
    if (seg.code) continue;
    processProseSegment(seg.text, null, hrefs);
  }
  return hrefs;
}

// Unpacked verbatim from the pinned release archive raysynapse-<version>-web.zip under out/site/viewer/.
// Its 15 unresolved relative links (examples/* and docs/engineering/last-coal-plan.md) are repository-root provenance
// pointers from NOTICES.md rather than generated site guide copies.
export const EXCLUDED_SITE_MD = new Set(["viewer/NOTICES.md"]);

// Verify llms.txt layout, every link in llms.txt AND every relative link in every Markdown copy
// across the built site (outside EXCLUDED_SITE_MD) resolves inside output (I8, m-g).
export function validateLlmsSite(output) {
  const errors = [];
  const llmsPath = output + "/llms.txt";
  const fullPath = output + "/llms-full.txt";
  if (!existsSync(llmsPath)) return ["Missing llms.txt"];
  if (!existsSync(fullPath)) errors.push("Missing llms-full.txt");
  const llms = readFileSync(llmsPath, "utf8");
  if (llms.indexOf("](llms-typescript.txt)") > llms.indexOf("## API digest")) errors.push("llms.txt has to start with the first steps");
  if (!/^# RaySynapse\b/m.test(llms)) errors.push("llms.txt missing '# RaySynapse' title");
  if (!/^> /m.test(llms)) errors.push("llms.txt missing blockquote summary");
  if (!/^## Optional\b/m.test(llms)) errors.push("llms.txt missing '## Optional' section");
  let linkCount = 0;
  for (const [, href] of llms.matchAll(/\[[^\]]+\]\(([^)\s]+)\)/g)) {
    ++linkCount;
    if (/^https?:\/\//i.test(href)) continue;
    const cleanHref = decodeURIComponent(href.split(/[?#]/)[0]);
    const target = output + "/" + cleanHref + (cleanHref.endsWith("/") ? "index.html" : "");
    if (!existsSync(target)) errors.push(`Broken llms.txt link: ${href}`);
  }
  if (linkCount < 40) errors.push(`llms.txt has too few links (${linkCount})`);

  const mdCopies = [];
  for (const [, id] of [...pages, ["", ""]]) {
    const rel = route(id) + "index.md";
    const mdCopy = output + "/" + rel;
    if (!existsSync(mdCopy)) errors.push(`Missing plain Markdown copy: ${mdCopy}`);
    else mdCopies.push(rel);
  }
  for (const dir of ["docs/api", "docs/recipes"]) {
    const absDir = output + "/" + dir;
    if (!existsSync(absDir)) continue;
    for (const f of readdirSync(absDir)) {
      if (f.endsWith(".md")) mdCopies.push(dir + "/" + f);
    }
  }
  for (const entry of readdirSync(output, { recursive: true })) {
    const rel = String(entry).replaceAll("\\", "/");
    if (rel.endsWith(".md") && !EXCLUDED_SITE_MD.has(rel)) mdCopies.push(rel);
  }
  const uniqueCopies = [...new Set(mdCopies)];
  for (const rel of uniqueCopies) {
    const text = readFileSync(output + "/" + rel, "utf8");
    const baseDir = path.dirname(rel);
    for (const rawHref of collectMarkdownLinks(text)) {
      const href = rawHref.replace(/^<|>$/g, "");
      if (!href || /^(#|https?:|mailto:|data:)/i.test(href)) continue;
      const cleanHref = decodeURIComponent(href.split(/[?#]/)[0]);
      if (!cleanHref) continue;
      const resolvedRel = path.normalize(path.join(baseDir, cleanHref));
      if (resolvedRel.startsWith("..")) {
        errors.push(`Escaping link in ${rel}: ${href}`);
        continue;
      }
      const target = output + "/" + resolvedRel + (resolvedRel.endsWith("/") ? "index.html" : "");
      if (!existsSync(target)) errors.push(`Broken link in ${rel}: ${href} -> ${resolvedRel}`);
    }
  }
  if (existsSync(fullPath)) {
    const fullText = readFileSync(fullPath, "utf8");
    if (!fullText.includes("engine::stage::Stage")) errors.push("llms-full.txt missing API digest content");
    if (!fullText.includes("setSunCascades")) errors.push("llms-full.txt missing sun cascades recipe/digest");
  }
  return errors;
}
