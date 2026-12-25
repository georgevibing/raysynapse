// SPDX-License-Identifier: MIT
// What the npm package takes from the C++ headers. generate.mjs reads this and the headers.
//
// Options are generated: a new field of a struct below reaches TypeScript by itself. Name a field
// in `skip` with the reason to leave it out. Methods are written by hand in src/ and
// native/bridge.cpp: every public method of a class below is listed here with where TypeScript
// has it, or why it does not. bindings.test.mjs fails for a field or method nobody decided on.

const pipeline = 'engine/device/pipeline.hpp', stage = 'engine/stage/stage.hpp', lights = 'engine/render/lights.hpp';
const rig = 'engine/render/camera-rig.hpp', director = 'engine/render/camera-director.hpp', shots = 'engine/render/camera-shots.hpp';

// Structs in the order of the generated table. `state` structs are read-only results.
export const structs = [
  {
    name: 'Quality', cpp: 'engine::gpu::Quality', file: pipeline,
    skip: {
      photometric: 'always on in the package',
      debugDraw: 'the shapes are filled in C++ for now',
      tracing: 'browsers have no ray tracing',
      rayShadows: 'browsers have no ray tracing',
      computeBend: 'needs a bend field, which only C++ supplies',
      environment: 'set with the sky option',
      sky: 'set with the sky option',
      atmosphere: 'the atmosphere programs are not in the package',
      skinning: 'set by the renderer option animation',
      shaders: 'surface shaders need the Slang compiler', hostPictures: 'surface shaders need the Slang compiler',
      alternateRaster: 'quality levels are switched with setQuality',
      resolve: 'a custom resolve needs the Slang compiler',
      field: 'field programs need the Slang compiler',
      volumes: 'live fire and smoke are not in the package yet',
      volumeCells: 'live fire and smoke are not in the package yet',
      volumeTechnique: 'live fire and smoke are not in the package yet',
      bakedLight: 'needs light worked out ahead of time in C++',
      materialMaps: 'cannot be combined with loading models during play',
      probeEnvironment: 'needs a second baked environment',
      reflectionPlanes: 'set with setReflectionPlanes',
    },
  },
  {
    name: 'Effects', cpp: 'engine::gpu::Effects', file: pipeline,
    skip: {
      seaLevel: 'the atmosphere programs are not in the package',
      atmosphereSteps: 'the atmosphere programs are not in the package',
      probes: 'needs a second baked environment',
      resolve: 'a custom resolve needs the Slang compiler',
      firstPackedDraw: 'set by the stage',
      packedMotion: 'set by the stage',
      rayShadows: 'browsers have no ray tracing',
      lastPass: 'draws with the graphics interface of C++',
      debugDraw: 'the shapes are filled in C++ for now',
    },
    lists: { outlines: true, cutaways: true }, // Always all of them.
  },
  { name: 'Outline', cpp: 'engine::gpu::Outline', file: 'engine/device/outline.hpp' },
  { name: 'Cutaway', cpp: 'engine::gpu::Cutaway', file: 'engine/device/cutaway.hpp' },
  { name: 'Finish', cpp: 'engine::gpu::Finish', file: pipeline },
  { name: 'Exposure', cpp: 'engine::gpu::Exposure', file: 'engine/device/output.hpp' },
  { name: 'AmbientOcclusion', cpp: 'engine::gpu::AmbientOcclusion', file: 'engine/device/ambient-occlusion.hpp' },
  { name: 'ContactShadows', cpp: 'engine::gpu::ContactShadows', file: 'engine/device/contact-shadows.hpp' },
  { name: 'Fog', cpp: 'engine::gpu::Fog', file: 'engine/device/fog.hpp', lists: { volumes: 'volumeCount' } },
  { name: 'FogVolume', cpp: 'engine::gpu::FogVolume', file: 'engine/device/fog.hpp' },
  { name: 'ScreenReflections', cpp: 'engine::gpu::ScreenReflections', file: 'engine/device/reflections.hpp' },
  { name: 'ReflectionPlane', cpp: 'engine::gpu::ReflectionPlane', file: 'engine/device/reflections.hpp' },
  {
    name: 'Lighting', cpp: 'engine::gpu::Lighting', file: 'engine/device/device.hpp',
    skip: Object.fromEntries(['pointPosition', 'pointIntensity', 'spotDirection', 'spotInnerCos', 'spotOuterCos', 'fogColor', 'fogDensity']
      .map((name) => [name, 'only the forward Device reads it. Use addLight and effects.fog'])),
  },
  {
    name: 'ViewSettings', cpp: 'engine::render::ViewInput', file: 'engine/render/frame.hpp',
    skip: {
      camera: 'set with renderer.camera', width: 'follows the canvas', height: 'follows the canvas',
      time: 'counted by the renderer', cut: 'set with camera.cut()', shot: 'set with camera.cut()', gpuDriven: 'only the forward Device draws it',
    },
  },
  { name: 'Output', cpp: 'engine::gpu::Output', file: 'engine/device/output.hpp' },
  { name: 'BodyShade', cpp: 'engine::render::shade::Options', file: 'engine/render/body-shade.hpp' },
  { name: 'LightGrid', cpp: 'engine::render::lights::Options', file: lights },
  { name: 'LightSettings', cpp: 'engine::render::lights::Light', file: lights, skip: { bakedLamp: 'needs light worked out ahead of time in C++' } },
  { name: 'IndirectSurface', cpp: 'engine::gpu::IndirectSurface', file: pipeline },
  {
    name: 'Material', cpp: 'engine::render::Material', file: 'engine/render/material.hpp', readonly: ['name'],
    skip: {
      albedo: 'set with model.setTexture', normal: 'set with model.setTexture', orm: 'set with model.setTexture',
      wireframe: 'only the forward Device draws it',
      shader: 'surface shaders need the Slang compiler', parameters: 'surface shaders need the Slang compiler',
      displacement: 'surface shaders need the Slang compiler',
    },
  },
  {
    name: 'MaterialLobes', cpp: 'engine::render::MaterialLobes', file: 'engine/render/lobes.hpp',
    skip: Object.fromEntries(['transmissionMap', 'sheenColourMap', 'sheenRoughnessMap', 'anisotropyMap', 'specularMap', 'specularColourMap', 'coatMap', 'coatRoughnessMap', 'coatNormalMap']
      .map((name) => [name, 'comes with the model file']).concat([['scatterMap', 'set with model.setTexture or model.bakeThickness']])),
  },
  { name: 'Budget', cpp: 'engine::stage::Budget', file: stage },
  { name: 'Lens', cpp: 'engine::camera::Lens', file: rig },
  { name: 'CameraState', cpp: 'engine::camera::State', file: rig },
  { name: 'Body', cpp: 'engine::camera::Body', file: rig },
  {
    name: 'Orbit', cpp: 'engine::camera::Orbit', file: rig,
    skip: Object.fromEntries(['place', 'aside', 'back', 'goal', 'was', 'idle', 'seen', 'jumps'].map((name) => [name, 'kept from frame to frame by the camera itself'])),
  },
  { name: 'Offer', cpp: 'engine::camera::Offer', file: director, skip: { name: 'the first argument of cameras.offer' } },
  { name: 'Comfort', cpp: 'engine::camera::Comfort', file: director },
  { name: 'CameraKey', cpp: 'engine::camera::Key', file: shots },
  { name: 'FilmShot', cpp: 'engine::camera::Shot', file: shots, skip: { keys: 'a list beside the other fields of a shot' } },
  { name: 'StageStats', cpp: 'engine::stage::Stats', file: stage, state: true },
  { name: 'LightStats', cpp: 'engine::render::lights::Stats', file: lights, state: true },
  { name: 'ShadowStats', cpp: 'engine::render::shadows::Stats', file: 'engine/render/shadow-pages.hpp', state: true },
  { name: 'BodyShadeStats', cpp: 'engine::render::shade::Stats', file: 'engine/render/body-shade.hpp', state: true },
  { name: 'TemporalState', cpp: 'engine::gpu::TemporalState', file: pipeline, state: true },
  { name: 'ReflectionState', cpp: 'engine::gpu::ReflectionState', file: 'engine/device/reflections.hpp', state: true },
  { name: 'OutlineState', cpp: 'engine::gpu::OutlineState', file: 'engine/device/outline.hpp', state: true, skip: { area: 'pixels, for tests' } },
  { name: 'GeometryState', cpp: 'engine::gpu::GeometryState', file: pipeline, state: true },
  { name: 'CullingState', cpp: 'engine::gpu::CullingState', file: pipeline, state: true },
  { name: 'ImageState', cpp: 'engine::stage::ImageState', file: 'engine/stage/images.hpp', state: true },
  { name: 'LightPointState', cpp: 'engine::gpu::LightPointState', file: 'engine/device/light-points.hpp', state: true },
  { name: 'OutputState', cpp: 'engine::gpu::OutputState', file: 'engine/device/output.hpp', state: true },
  { name: 'ExposureReading', cpp: 'engine::gpu::ExposureReading', file: 'engine/device/output.hpp', state: true },
  { name: 'RasterStorage', cpp: 'engine::gpu::RasterStorage', file: pipeline, state: true },
  {
    name: 'TextureStats', cpp: 'engine::gpu::TextureStats', file: 'engine/device/device.hpp', state: true,
    skip: { uploadedMask: 'a bit mask. count and preferredFormat say the same', support: 'the adapter reports it' },
  },
];

// Enums whose C++ name says too little without its namespace.
export const enumNames = { Method: 'LightMethod', Format: 'TextureFormat', Stop: 'LimitStop', Stage: 'SoundStage', Status: 'SoundStatus', Type: 'ActionType' };

// Structs of the pipeline headers that are not options of the package, so that a new one is noticed.
export const otherStructs = {
  [rig]: { Smooth: 'inside a follow camera', Subject: 'the arguments of FollowCamera.update and teleport', Fly: 'a page flies with a camera of its own' },
  [director]: { Frame: 'inside cameras.step' },
  [pipeline]: {
    ResolveTexture: 'custom resolve', ResolveProgram: 'custom resolve', ResolveFrame: 'custom resolve',
    FieldProgram: 'field programs', FieldRange: 'field programs', FieldNode: 'field programs', FieldCopy: 'field programs', FieldFrame: 'field programs',
    RasterProfile: 'inside setQuality', ViewProfile: 'inside setQuality', InferredFlag: 'a plain boolean in TypeScript',
    SceneStorage: 'returned by sync, which the frame loop calls', DeviceLimits: 'the page asks for them, up to 1 GB', MaterialMapVersion: 'material maps',
  },
  [stage]: {
    Model: 'the class Model', Object: 'the class SceneObject', Full: 'an error with the code budget', UpdateReport: 'an error with the code animation',
    ObjectInfo: 'renderer.objects', PartInfo: 'for the C++ inspector', Hit: 'returned by pick and raycast', Policy: 'inside the frame loop',
  },
};

const skipped = (reason) => ({ skip: reason });
const slang = skipped('needs the Slang compiler'), targets = skipped('one view a renderer. Make a second renderer for another canvas');

// Every public method by class. A string says where TypeScript has it. `overloads` counts them when there is more than one.
export const classes = [
  {
    cpp: 'engine::stage::Stage', file: stage,
    methods: {
      Stage: 'createRenderer', scene: { skip: 'the renderer owns it', overloads: 2 }, policy: skipped('inside the frame loop'),
      detail: { to: 'Renderer.detail', overloads: 2 }, skinning: skipped('inside createRenderer'),
      budget: { to: 'createRenderer budget', overloads: 2 }, images: 'Renderer.stats', textureSupport: skipped('inside the frame loop'), setTextureSupport: skipped('inside the frame loop'),
      reserve: 'Renderer.reserve', load: { to: 'Renderer.load, Renderer.createMesh', overloads: 2 }, unload: 'Model.unload',
      spawn: 'Renderer.spawn', remove: 'SceneObject.remove', alive: 'SceneObject.alive', loaded: 'Model.loaded', visible: 'SceneObject.visible',
      modelOf: 'SceneObject.model', modelName: 'Model.name', clipName: 'Model.clips', objects: 'Renderer.objects', info: 'Renderer.objects', part: skipped('for the C++ inspector'),
      move: 'SceneObject.position, rotation, scale', where: skipped('TypeScript keeps the placement'), tint: 'SceneObject.tint', glow: 'SceneObject.glow', layers: 'SceneObject.layers', outline: 'SceneObject.outline', cutaway: 'SceneObject.cutaway',
      opacity: 'SceneObject.opacity', show: { to: 'SceneObject.visible, SceneObject.showPart', overloads: 2 }, reshape: 'Model.reshape',
      materials: 'Model.materials', material: 'Model.material', retexture: 'Model.setTexture', bakeThickness: 'Model.bakeThickness', fitCornea: 'Model.fitCornea', clip: 'SceneObject.play', clips: 'Model.clips',
      shareClips: 'Model.shareClips', fitBodyShade: 'Model.fitBodyShade', bodyShade: skipped('inside the frame loop'), duration: 'Model.duration',
      play: { to: 'SceneObject.play', overloads: 2 }, player: skipped('its calls are on SceneObject'), rig: skipped('for the C++ animation graph'),
      animated: 'Model.animated', bounds: { to: 'Model.bounds', overloads: 2 }, pick: { to: 'Renderer.pick, Renderer.raycast', overloads: 2 }, update: skipped('inside the frame loop'),
      faces: 'Model.triangles', limbs: skipped('for ragdolls in C++'), pendingEditBytes: skipped('the frame loop sends edits at once'), sync: skipped('inside the frame loop'), stats: 'Renderer.stats',
    },
  },
  {
    cpp: 'engine::gpu::Pipeline', file: pipeline,
    methods: {
      Pipeline: 'createRenderer', adapter: skipped('the GPUAdapter of the page reports it'), textureStats: 'Renderer.stats', compressionSupport: skipped('inside the frame loop'),
      localMemoryHeadroom: skipped('no browser reports it'), limits: skipped('the page asks for them, up to 1 GB'), compiling: 'Renderer.ready', tracing: skipped('browsers have no ray tracing'), shadowTechnique: skipped('always raster in a browser'), rayShadows: skipped('browsers have no ray tracing'),
      diffuseLight: 'Renderer.stats', diffuseLimited: 'Renderer.stats', lightPoints: 'Renderer.stats', occlusionTraced: 'Renderer.stats', contactShadows: 'Renderer.stats', contactLamps: 'Renderer.stats', diffuseBytes: 'Renderer.stats',
      editable: skipped('always true in the package'), prepareTexture: skipped('inside the frame loop'), resize: 'Renderer.resize', temporalState: 'Renderer.stats', reflectionState: 'Renderer.stats', outlineState: 'Renderer.stats', debugDrawStats: skipped('the shapes are filled in C++ for now'), lost: skipped('onError hears it'), loseDevice: skipped('device.destroy() does it'), memory: skipped('C++ only for now'), layerShown: skipped('effects.finish.layer takes a name'), shows: skipped('effects.finish.layer takes a name'), layerAfter: skipped('effects.finish.layer takes a name'), virtualGeometry: 'Renderer.stats', occlusionCulling: 'Renderer.stats',
      hasScreenReflections: skipped('prepared when a scene needs it'), hasLobes: skipped('prepared when a scene needs it'), hasScatterBlur: skipped('prepared when a scene needs it'), coatMapsLimited: 'Renderer.stats', scatterMode: 'Renderer.stats', focusBlur: 'Renderer.stats',
      rasterProfile: skipped('inside setQuality'), selectRaster: { skip: 'inside setQuality', overloads: 2 }, selectViews: skipped('inside setQuality'), viewProfile: skipped('inside setQuality'),
      reset: 'Renderer.resetHistory', setTargets: targets, targetStorage: targets, rasterStorage: 'Renderer.stats', present: targets, renderTo: targets,
      setOutput: 'Renderer.output', output: 'Renderer.stats', exposure: { to: 'Renderer.stats', overloads: 2 },
      setHud: skipped('put HTML over the canvas'), setMaterialMaps: skipped('use Model.setTexture'), cacheMaterialMaps: skipped('use Model.setTexture'), selectMaterialMaps: skipped('use Model.setTexture'),
      edit: skipped('inside the frame loop'), setTerrainLayers: skipped('terrain is not in the package yet'), paintTerrainLayers: skipped('terrain is not in the package yet'),
      paint: skipped('surface shaders need the Slang compiler'),
      setIndirectSurfaces: 'Renderer.setIndirectSurfaces', setLights: 'Renderer.addLight', lightStats: 'Renderer.stats', setBodyShade: 'Renderer.bodyShade', bodyShadeStats: 'Renderer.stats',
      setVolumes: skipped('live fire and smoke are not in the package yet'), volumeState: skipped('live fire and smoke are not in the package yet'),
      setShadowPages: skipped('the package fits the sun cascades'), setSunCascades: 'Renderer.setSunShadows', shadowStats: 'Renderer.stats',
      setTriangleOrder: skipped('cannot be combined with GPU animation'), triangleOrderStats: skipped('cannot be combined with GPU animation'),
      pollField: slang, drawField: slang, draw: 'Renderer.render', capture: skipped('Windows only. Use canvas.toBlob after renderer.render'),
    },
  },
  {
    cpp: 'engine::camera::Director', file: director,
    methods: {
      offer: 'Cameras.offer', step: 'Cameras.step', frame: skipped('inside step'), shown: 'Cameras.shown', shake: 'Cameras.shake', live: 'Cameras.live',
      progress: 'Cameras.progress', changed: 'Cameras.changed', pulled: 'Cameras.pulled', room: 'Cameras.room', cut: 'Cameras.cut', why: 'Cameras.why',
    },
  },
  {
    cpp: 'engine::camera::Film', file: shots,
    methods: {
      Film: { to: 'Cameras.film', overloads: 2 }, length: 'Film.length', time: 'Film.time', shot: 'Film.shot', playing: 'Film.playing',
      play: 'Film.play', stop: 'Film.stop', update: 'Film.update', passed: 'Film.passed', state: 'Film.state',
    },
  },
  { cpp: 'engine::camera::Rail', file: shots, methods: { Rail: 'Cameras.rail', length: 'Rail.length', at: 'Rail.at of Cameras.rail', nearest: 'Rail.nearest' } },
  {
    cpp: 'engine::animation::Player', file: 'engine/animation/animation.hpp',
    methods: {
      bind: skipped('inside spawn'), bound: skipped('inside spawn'), boundTo: skipped('inside spawn'), play: 'SceneObject.play', resumeFrom: skipped('for reloading assets in C++'),
      advance: skipped('inside the frame loop'), drive: skipped('for the C++ animation graph'), driven: skipped('for the C++ animation graph'), seek: 'SceneObject.seek',
      time: 'SceneObject.time', clip: 'SceneObject.clip', finished: 'SceneObject.finished', looping: skipped('the page said so in play'),
      layer: skipped('lost at the next frame without the C++ animation graph'), rotate: skipped('lost at the next frame without the C++ animation graph'),
      morph: skipped('lost at the next frame without the C++ animation graph'), retimeMorph: skipped('lost at the next frame without the C++ animation graph'),
      aim: skipped('lost at the next frame without the C++ animation graph'), reach: skipped('lost at the next frame without the C++ animation graph'),
      locals: skipped('for the C++ animation graph'), joints: skipped('for the C++ animation graph'), weights: skipped('for the C++ animation graph'),
      writePalette: skipped('inside the frame loop'), skin: skipped('inside the frame loop'), minimum: skipped('use Model.bounds'), maximum: skipped('use Model.bounds'),
    },
  },
];

// The sound module, a WebAssembly module of its own. See src/sound.ts and native/sound.cpp.
const sound = 'engine/sound/sound.hpp';
const sounds = {
  enumFiles: ['engine/sound/backend.hpp'],
  constants: [{ name: 'groups', of: 'Group', file: sound }],
  structs: [
    { name: 'Voice', cpp: 'engine::sound::Voice', file: sound, state: true },
    { name: 'Group', cpp: 'engine::sound::Group', file: sound },
    { name: 'Cone', cpp: 'engine::sound::Cone', file: sound },
    {
      name: 'Space', cpp: 'engine::sound::Space', file: sound,
      choices: { curve: { name: 'Falloff', of: 'engine::sound::curves', values: ['natural', 'linear', 'flat'], comment: 'How the volume falls with the distance: half as loud at twice the distance, in a straight line, or not at all up to `reach`.' } },
    },
    { name: 'Room', cpp: 'engine::sound::Room', file: sound },
    { name: 'Zone', cpp: 'engine::sound::Zone', file: sound, listed: true },
    { name: 'Barrier', cpp: 'engine::sound::Barrier', file: sound },
    { name: 'Muffle', cpp: 'engine::sound::Muffle', file: sound },
    { name: 'Duck', cpp: 'engine::sound::Duck', file: sound },
    { name: 'Part', cpp: 'engine::sound::Part', file: sound, listed: true },
    { name: 'Limit', cpp: 'engine::sound::Limit', file: sound },
    { name: 'Play', cpp: 'engine::sound::Play', file: sound },
    { name: 'Vary', cpp: 'engine::sound::Vary', file: sound },
    { name: 'Curve', cpp: 'engine::sound::Curve', file: sound },
    { name: 'Loop', cpp: 'engine::sound::Loop', file: sound, listed: true },
    { name: 'Layer', cpp: 'engine::sound::Layer', file: sound },
    { name: 'Music', cpp: 'engine::sound::Music', file: sound },
    { name: 'Change', cpp: 'engine::sound::Change', file: sound },
    { name: 'Listener', cpp: 'engine::sound::Listener', file: sound },
    { name: 'Config', cpp: 'engine::sound::Config', file: sound, skip: { output: 'a mixer without speakers is for C++ tests' } },
    { name: 'Info', cpp: 'engine::sound::Info', file: sound, state: true },
    { name: 'State', cpp: 'engine::sound::State', file: sound, state: true },
    { name: 'Heard', cpp: 'engine::sound::Heard', file: sound, state: true },
    { name: 'Problem', cpp: 'engine::sound::Problem', file: sound, state: true },
  ],
  otherStructs: { [sound]: { Sound: 'TypeScript plays by name' } },
  classes: [
    {
      cpp: 'engine::sound::Mixer', file: sound,
      methods: {
        Mixer: { to: 'createSounds', overloads: 2 }, load: { to: 'Sounds.load', overloads: 2 }, unload: 'Sounds.unload', reload: skipped('a page has no folder. Load the name again'),
        info: 'Sounds.info', ready: 'Sounds.ready', play: { to: 'Sounds.play', overloads: 2 }, vary: 'Sounds.vary', drive: { to: 'Sounds.drive', overloads: 2 },
        stop: { to: 'Sounds.stop', overloads: 2 }, pause: { to: 'Sounds.pause', overloads: 2 }, resume: { to: 'Sounds.resume', overloads: 2 },
        volume: { to: 'Sounds.volume', overloads: 3 }, pitch: 'Sounds.pitch', treble: { to: 'Sounds.treble', overloads: 2 },
        music: { to: 'Sounds.music', overloads: 2 }, stopMusic: 'Sounds.stopMusic', layer: 'Sounds.layer', beat: 'Sounds.beat', move: { to: 'Sounds.move', overloads: 2 }, playing: 'Sounds.playing',
        group: 'Sounds.group', duck: 'Sounds.duck', save: { to: 'Sounds.save', overloads: 2 }, blend: 'Sounds.blend', level: 'Sounds.level', measure: 'Sounds.measure',
        limit: { to: 'Sounds.limit', overloads: 3 }, priority: 'Sounds.priority', listen: { to: 'Sounds.listen', overloads: 2 }, headphones: 'Sounds.headphones',
        rooms: { to: 'Sounds.rooms', overloads: 2 }, walls: 'Sounds.walls', restart: 'Sounds.restart', update: 'Sounds.update',
        state: 'Sounds.state', problems: 'Sounds.problems', voices: 'Sounds.voices', why: 'Sounds.why', json: 'Sounds.json',
      },
    },
  ],
};

// The input module, one more of its own. See src/input.ts and native/input.cpp.
const input = 'engine/input/input.hpp', shape = 'engine/input/shape.hpp', controls = 'engine/input/controls.cpp';
const inputs = {
  given: true, // Structs for the options of a call, though none has a list.
  alsoEnums: ['Type', 'Source'],
  names: [
    { name: 'Key', comment: 'A key by its place, as `KeyboardEvent.code` names it. `KeyW` is above `KeyS` on every layout.', file: 'engine/input/keys.hpp', find: /auto keys = std::to_array<KeyInfo>\(\{([\s\S]*?)\n\}\);/, each: /\{Key::\w+, "(\w+)"/g },
    { name: 'MouseControl', comment: 'Buttons, the wheel, and how far the mouse moved: `move` while the game holds it and `drag` with a button down.', file: controls, find: /mouseNames\[\]\{([^}]*)\}/, prefix: 'Mouse.' },
    { name: 'PadControl', comment: 'The parts of a gamepad by their place, because makers print different letters on them. `south` is A, Cross or B.', file: controls, find: /padNames\[\]\{([^}]*)\}/, prefix: 'Pad.' },
    { name: 'TouchControl', comment: 'A tap of the picture, a finger that drags it, and what the page draws: an element with `data-input="Touch.stick"` is a stick.', file: controls, find: /touchNames\[\]\{([^}]*)\}/, prefix: 'Touch.' },
  ],
  structs: [
    { name: 'DeviceInfo', cpp: 'engine::input::DeviceInfo', file: input, state: true, skip: { id: 'a number in TypeScript. See src/input.ts' } },
    { name: 'Contact', cpp: 'engine::input::Contact', file: input, state: true },
    { name: 'Rumble', cpp: 'engine::input::Rumble', file: input },
    { name: 'StickShape', cpp: 'engine::input::StickShape', file: shape },
    { name: 'PressPoints', cpp: 'engine::input::PressPoints', file: shape },
    { name: 'Settings', cpp: 'engine::input::Settings', file: input },
  ],
  otherStructs: {
    [input]: {
      Device: 'a number in TypeScript', Event: 'Happening in src/input.ts', Window: 'createDevices takes the canvas', Id: 'actions and sets have names in TypeScript',
      Action: 'ActionInput in src/input.ts, by name', Prompt: 'in src/input.ts, with the control as text', Change: 'in src/input.ts, with the controls as text',
    },
  },
  classes: [
    {
      cpp: 'engine::input::Devices', file: input,
      methods: {
        Devices: { to: 'createDevices', overloads: 2 }, poll: 'Devices.poll', advance: 'Devices.advance', now: 'Devices.now', events: 'Devices.events', list: 'Devices.list', find: 'Devices.find',
        keyboard: 'Devices.keyboard', mouse: 'Devices.mouse', touch: 'Devices.touch', connect: 'Devices.connect', disconnect: 'Devices.disconnect', post: { to: 'Devices.post', overloads: 2 },
        focusLost: 'Devices.focusLost', capture: 'Devices.capture', captured: 'Devices.captured', pointer: 'Devices.pointer', contacts: 'Devices.contacts', rumble: 'Devices.rumble', stopRumble: 'Devices.stopRumble',
        pressed: 'Devices.pressed', record: 'Devices.record', recording: 'Devices.recording', play: 'Devices.play', stop: 'Devices.stop', playing: 'Devices.playing', interrupted: 'Devices.interrupted', label: 'Devices.label',
        write: skipped('a page has text fields'), writing: skipped('a page has text fields'), typed: skipped('a page has text fields'), use: skipped('a page prevents the default itself'),
      },
    },
    {
      cpp: 'engine::input::State', file: input,
      methods: {
        pressed: 'State.pressed', presses: 'State.presses', down: 'State.down', released: 'State.released', cancelled: 'State.cancelled', heldFor: 'State.heldFor', longPressed: 'State.longPressed', longPress: 'State.longPress',
        tapped: 'State.tapped', doubleTapped: 'State.doubleTapped', repeated: 'State.repeated', take: 'State.take', axis: 'State.axis', stick: 'State.stick', look: 'State.look', change: 'State.change', navigate: 'State.navigate', now: 'State.now',
      },
    },
    {
      cpp: 'engine::input::Actions', file: input,
      methods: {
        Actions: 'Devices.actions', update: 'Actions.update', step: 'Actions.step', enable: 'Actions.enable', disable: 'Actions.disable', enabled: 'Actions.enabled', list: 'Actions.list',
        settings: { to: 'Actions.settings', overloads: 2 }, action: skipped('names are the actions in TypeScript'), toggle: 'Actions.toggle', problems: 'Actions.problems', source: 'Actions.source',
        prompt: { to: 'Actions.prompt', overloads: 2 }, text: 'Actions.text', listen: 'Actions.listen', stopListening: 'Actions.stopListening', listening: 'Actions.listening', heard: 'Actions.heard',
        bind: { to: 'Actions.bind', overloads: 2 }, reset: { to: 'Actions.reset', overloads: 2 }, without: 'Actions.without', save: 'Actions.save', load: 'Actions.load', rumble: 'Actions.rumble', own: 'Actions.own', disown: 'Actions.disown',
      },
    },
  ],
};

// The save module. Its few options are written by hand in src/save.ts, because values cross as bytes there.
const store = 'engine/save/store.hpp', choices = 'engine/save/settings.hpp', byHand = 'in src/save.ts';
const saves = {
  structs: [],
  otherStructs: {
    [store]: { Parts: byHand, Store: byHand, Result: byHand, Picture: byHand, Facts: byHand, Entry: byHand, Loaded: byHand },
    [choices]: { Settings: byHand },
  },
  classes: [
    {
      cpp: 'engine::save::Parts', file: store,
      methods: { put: 'Parts.put', get: 'Parts.get', packed: { ...skipped('bytes of your own are a Uint8Array in put'), overloads: 2 }, has: 'Parts.has', remove: 'Parts.remove', names: 'Parts.names', empty: skipped('names.length tells it'), clear: skipped('make new ones with Saves.parts') },
    },
    {
      cpp: 'engine::save::Store', file: store,
      methods: {
        Store: { to: 'openSaves', overloads: 1 }, save: 'Saves.save', autosave: 'Saves.autosave', load: 'Saves.load', list: 'Saves.list', remove: 'Saves.remove', restore: 'Saves.restore', removeAll: 'Saves.removeAll',
        take: 'Saves.take', give: 'Saves.give', update: skipped('Saves calls it while something is under way'), finish: skipped('a page cannot wait, and Saves goes on by itself'), leave: skipped('the page calls it when it is hidden'),
        busy: 'Saves.busy', sinceSave: 'Saves.sinceSave', folder: skipped('a browser has none'), persistent: 'Saves.persistent',
      },
    },
    {
      cpp: 'engine::save::Settings', file: choices,
      methods: {
        Settings: 'openSettings', get: { to: 'Settings.get', overloads: 3 }, set: 'Settings.set', has: 'Settings.has', remove: 'Settings.remove', clear: 'Settings.clear', names: 'Settings.names',
        update: skipped('Settings writes by itself after a change'), write: 'Settings.write', json: { to: 'Settings.json and Settings.replace', overloads: 2 }, problems: 'Settings.problems',
      },
    },
  ],
};

// The navigation module. See src/navigation.ts and native/navigation.cpp.
const navigation = 'engine/navigation/navigation.hpp', crowd = 'engine/navigation/crowd.hpp', inScript = 'in src/navigation.ts';
const noLines = skipped('the package draws no debug lines');
const ground = {
  given: true,
  alsoEnums: ['Is', 'Doing', 'Why'],
  structs: [
    { name: 'Body', cpp: 'engine::navigation::Body', file: navigation },
    { name: 'Settings', cpp: 'engine::navigation::Settings', file: navigation, skip: { threads: 'a browser has none, and update() builds the ground' } },
    { name: 'Who', cpp: 'engine::navigation::Who', file: navigation, skip: { price: 'a list of any length in src/navigation.ts' } },
    { name: 'Reach', cpp: 'engine::navigation::Reach', file: navigation },
    { name: 'LinkSettings', cpp: 'engine::navigation::LinkSettings', file: navigation, skip: { fromOn: 'LinkOptions in src/navigation.ts has it', toOn: 'LinkOptions in src/navigation.ts has it' } },
    { name: 'Stats', cpp: 'engine::navigation::Stats', file: navigation, state: true },
    { name: 'AgentSettings', cpp: 'engine::navigation::AgentSettings', file: crowd, skip: { who: 'AgentOptions in src/navigation.ts has it', on: 'AgentOptions in src/navigation.ts has it' } },
    { name: 'Go', cpp: 'engine::navigation::Go', file: crowd, skip: { on: 'GoOptions in src/navigation.ts has it' } },
    { name: 'CrowdSettings', cpp: 'engine::navigation::CrowdSettings', file: crowd },
  ],
  otherStructs: {
    [navigation]: {
      Pose: 'position and rotation in Place', Triangles: 'Mesh in src/navigation.ts', Shape: inScript, Handle: inScript, Spot: inScript, Corner: inScript, Path: inScript, Hit: inScript, Refused: inScript, Report: inScript, Area: inScript,
      Picture: 'the package draws no debug lines',
    },
    [crowd]: { Agent: 'a class in src/navigation.ts', Crossing: inScript },
  },
  classes: [
    {
      cpp: 'engine::navigation::Map', file: navigation,
      methods: {
        Map: { to: 'createMap', overloads: 2 }, add: 'NavigationMap.add', remove: { to: 'NavigationMap.remove', overloads: 6 }, update: 'NavigationMap.update', finish: 'NavigationMap.finish', bake: 'NavigationMap.bake', load: 'NavigationMap.load',
        stream: 'NavigationMap.stream', unload: 'NavigationMap.unload', loaded: 'NavigationMap.loaded', bakeOverview: 'NavigationMap.bakeOverview', loadOverview: 'NavigationMap.loadOverview',
        platform: 'NavigationMap.platform', drive: 'NavigationMap.drive', pose: 'NavigationMap.pose', now: 'NavigationMap.now',
        block: 'NavigationMap.block', mark: 'NavigationMap.mark', door: 'NavigationMap.door', open: { to: 'NavigationMap.open', overloads: 2 }, isOpen: 'NavigationMap.isOpen', link: 'NavigationMap.link',
        save: 'NavigationMap.save', restore: 'NavigationMap.restore', nearest: 'NavigationMap.nearest', path: 'NavigationMap.path', find: 'NavigationMap.find', take: 'NavigationMap.find', forget: skipped('an answer that nobody waits for costs one search'),
        fresh: 'NavigationMap.fresh', reaches: 'NavigationMap.reaches', line: 'NavigationMap.line', wall: 'NavigationMap.wall', slide: 'NavigationMap.slide', random: { to: 'NavigationMap.random and NavigationMap.randomNear', overloads: 2 },
        settings: skipped('the page gave them'), id: 'NavigationMap.id', stats: 'NavigationMap.stats', problems: 'NavigationMap.problems', draw: noLines,
      },
    },
    {
      cpp: 'engine::navigation::Crowd', file: crowd,
      methods: {
        Crowd: { to: 'NavigationMap.crowd', overloads: 2 }, add: 'Crowd.add', remove: 'Agent.remove', change: 'Agent.change', go: { to: 'Agent.go and Crowd.go', overloads: 2 }, follow: 'Agent.follow', stop: 'Agent.stop', place: 'Agent.place',
        update: 'Crowd.update', moved: 'Agent.moved', look: 'Crowd.look', agents: 'Crowd.agents', state: 'the fields of Agent', crossings: 'Crowd.crossings', waiting: 'Crowd.waiting', finish: 'Agent.finish', abort: 'Agent.abort',
        draw: noLines, save: 'Crowd.save', restore: 'Crowd.restore', id: skipped('Crowd.agent takes the number alone'),
      },
    },
  ],
};

// The WebAssembly modules of the package, each with its own table of options.
export const modules = { options: { structs, classes, otherStructs, enumFiles: ['engine/render/texture-format.hpp', 'engine/device/picture-layers.hpp'] }, sound: sounds, input: inputs, save: saves, navigation: ground };
