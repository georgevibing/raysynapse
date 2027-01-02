// SPDX-License-Identifier: MIT
// What the npm package takes from the C++ headers. generate.mjs reads this and the headers.
//
// Options are generated: a new field of a struct below reaches TypeScript by itself. Name a field
// in `skip` with the reason to leave it out. Methods are written by hand in src/ and
// native/bridge.cpp: every public method of a class below is listed here with where TypeScript
// has it, or why it does not. bindings.test.mjs fails for a field or method nobody decided on.

const pipeline = 'raysynapse/device/pipeline.hpp', stage = 'raysynapse/stage/stage.hpp', lights = 'raysynapse/render/lights.hpp';
const openSky = 'raysynapse/render/open-sky.hpp', highClouds = 'raysynapse/render/sky-high-clouds.hpp', weather = 'raysynapse/render/weather-state.hpp';
const player = 'raysynapse/animation/animation.hpp', faces = 'raysynapse/animation/face.hpp', swings = 'raysynapse/animation/swing.hpp';
const rig = 'raysynapse/render/camera-rig.hpp', shapesOver = 'raysynapse/render/debug-draw.hpp', director = 'raysynapse/render/camera-director.hpp', volume = 'raysynapse/device/volume.hpp', terrain = 'raysynapse/render/terrain.hpp', land = 'raysynapse/stage/terrain.hpp', levels = 'raysynapse/stage/level.hpp', shots = 'raysynapse/render/camera-shots.hpp';

// Structs in the order of the generated table. `state` structs are read-only results.
export const structs = [
  {
    name: 'Quality', cpp: 'raysynapse::gpu::Quality', file: pipeline,
    skip: {
      photometric: 'always on in the package',
      tracing: 'browsers have no ray tracing',
      rayShadows: 'browsers have no ray tracing',
      computeBend: 'needs a bend field, which only C++ supplies',
      environment: 'set with the sky option',
      sky: 'set with the sky option',
      atmosphere: 'the atmosphere programs are not in the package',
      skinning: 'set by the renderer option animation',
      shaders: 'the option shaders of createRenderer. Renderer.createTerrain adds the one for ground', hostPictures: 'the option pictures of createRenderer',
      alternateRaster: 'quality levels are switched with setQuality',
      resolve: 'a custom resolve needs the Slang compiler',
      field: 'field programs need the Slang compiler',
      bakedLight: 'needs light worked out ahead of time in C++',
      materialMaps: 'cannot be combined with loading models during play',
      probeEnvironment: 'needs a second baked environment',
      reflectionPlanes: 'set with setReflectionPlanes',
    },
  },
  {
    name: 'Effects', cpp: 'raysynapse::gpu::Effects', file: pipeline,
    skip: {
      seaLevel: 'the atmosphere programs are not in the package',
      atmosphereSteps: 'the atmosphere programs are not in the package',
      probes: 'needs a second baked environment',
      resolve: 'a custom resolve needs the Slang compiler',
      firstPackedDraw: 'set by the stage',
      packedMotion: 'set by the stage',
      rayShadows: 'browsers have no ray tracing',
      lastPass: 'draws with the graphics interface of C++',
      debugDraw: 'Renderer.debug has the shapes',
    },
    lists: { outlines: true, cutaways: true }, // Always all of them.
  },
  { name: 'Outline', cpp: 'raysynapse::gpu::Outline', file: 'raysynapse/device/outline.hpp' },
  { name: 'Cutaway', cpp: 'raysynapse::gpu::Cutaway', file: 'raysynapse/device/cutaway.hpp' },
  { name: 'Finish', cpp: 'raysynapse::gpu::Finish', file: pipeline },
  { name: 'Exposure', cpp: 'raysynapse::gpu::Exposure', file: 'raysynapse/device/output.hpp' },
  { name: 'AmbientOcclusion', cpp: 'raysynapse::gpu::AmbientOcclusion', file: 'raysynapse/device/ambient-occlusion.hpp' },
  { name: 'ContactShadows', cpp: 'raysynapse::gpu::ContactShadows', file: 'raysynapse/device/contact-shadows.hpp' },
  { name: 'Fog', cpp: 'raysynapse::gpu::Fog', file: 'raysynapse/device/fog.hpp', lists: { volumes: 'volumeCount' } },
  { name: 'FogVolume', cpp: 'raysynapse::gpu::FogVolume', file: 'raysynapse/device/fog.hpp' },
  { name: 'OpenSky', cpp: 'raysynapse::render::OpenSky', file: openSky, skip: { change: 'Renderer.blendSky writes it' } },
  { name: 'SkyAir', cpp: 'raysynapse::render::SkyAir', file: openSky },
  { name: 'SkyClouds', cpp: 'raysynapse::render::SkyClouds', file: openSky, lists: { storms: true } },
  { name: 'SkyStorm', cpp: 'raysynapse::render::SkyStorm', file: openSky },
  { name: 'SkyHighClouds', cpp: 'raysynapse::render::SkyHighClouds', file: highClouds, lists: { trails: true } },
  { name: 'SkyTrail', cpp: 'raysynapse::render::SkyTrail', file: highClouds },
  { name: 'SkyLook', cpp: 'raysynapse::render::SkyLook', file: 'raysynapse/render/sky-look.hpp' },
  { name: 'LightningLook', cpp: 'raysynapse::render::LightningLook', file: 'raysynapse/render/lightning-look.hpp' },
  { name: 'Weather', cpp: 'raysynapse::render::Weather', file: weather },
  { name: 'GroundWater', cpp: 'raysynapse::render::GroundWater', file: weather },
  { name: 'WeatherLook', cpp: 'raysynapse::gpu::WeatherLook', file: 'raysynapse/device/weather.hpp' },
  { name: 'ScreenReflections', cpp: 'raysynapse::gpu::ScreenReflections', file: 'raysynapse/device/reflections.hpp' },
  { name: 'ReflectionPlane', cpp: 'raysynapse::gpu::ReflectionPlane', file: 'raysynapse/device/reflections.hpp' },
  {
    name: 'Lighting', cpp: 'raysynapse::gpu::Lighting', file: 'raysynapse/device/device.hpp',
    skip: Object.fromEntries(['pointPosition', 'pointIntensity', 'spotDirection', 'spotInnerCos', 'spotOuterCos', 'fogColor', 'fogDensity']
      .map((name) => [name, 'only the forward Device reads it. Use addLight and effects.fog'])),
  },
  {
    name: 'ViewSettings', cpp: 'raysynapse::render::ViewInput', file: 'raysynapse/render/frame.hpp',
    skip: {
      camera: 'set with renderer.camera', width: 'follows the canvas', height: 'follows the canvas',
      time: 'counted by the renderer', cut: 'set with camera.cut()', shot: 'set with camera.cut()', gpuDriven: 'only the forward Device draws it',
    },
  },
  { name: 'Output', cpp: 'raysynapse::gpu::Output', file: 'raysynapse/device/output.hpp' },
  { name: 'BodyShade', cpp: 'raysynapse::render::shade::Options', file: 'raysynapse/render/body-shade.hpp' },
  { name: 'LightGrid', cpp: 'raysynapse::render::lights::Options', file: lights },
  { name: 'LightSettings', cpp: 'raysynapse::render::lights::Light', file: lights, skip: { bakedLamp: 'needs light worked out ahead of time in C++' } },
  { name: 'IndirectSurface', cpp: 'raysynapse::gpu::IndirectSurface', file: pipeline },
  {
    name: 'Material', cpp: 'raysynapse::render::Material', file: 'raysynapse/render/material.hpp', readonly: ['name'],
    skip: {
      albedo: 'set with model.setTexture', normal: 'set with model.setTexture', orm: 'set with model.setTexture',
      wireframe: 'only the forward Device draws it',
    },
    named: { shader: 'Which of your surface shaders draws it, by the name of its file, or null for the usual surface. See the option `shaders` of createRenderer.' },
  },
  {
    name: 'MaterialLobes', cpp: 'raysynapse::render::MaterialLobes', file: 'raysynapse/render/lobes.hpp',
    skip: Object.fromEntries(['transmissionMap', 'sheenColourMap', 'sheenRoughnessMap', 'anisotropyMap', 'specularMap', 'specularColourMap', 'coatMap', 'coatRoughnessMap', 'coatNormalMap']
      .map((name) => [name, 'comes with the model file']).concat([['scatterMap', 'set with model.setTexture or model.bakeThickness']])),
  },
  { name: 'Budget', cpp: 'raysynapse::stage::Budget', file: stage },
  { name: 'Lens', cpp: 'raysynapse::camera::Lens', file: rig },
  { name: 'CameraState', cpp: 'raysynapse::camera::State', file: rig },
  { name: 'Body', cpp: 'raysynapse::camera::Body', file: rig },
  {
    name: 'Orbit', cpp: 'raysynapse::camera::Orbit', file: rig,
    skip: Object.fromEntries(['place', 'aside', 'back', 'goal', 'was', 'idle', 'seen', 'jumps'].map((name) => [name, 'kept from frame to frame by the camera itself'])),
  },
  { name: 'Offer', cpp: 'raysynapse::camera::Offer', file: director, skip: { name: 'the first argument of cameras.offer' } },
  { name: 'Comfort', cpp: 'raysynapse::camera::Comfort', file: director },
  { name: 'Blinking', cpp: 'raysynapse::animation::Blinking', file: faces },
  { name: 'Gaze', cpp: 'raysynapse::animation::Gaze', file: faces },
  { name: 'GazeRange', cpp: 'raysynapse::animation::GazeRange', file: player },
  {
    name: 'FaceSetup', cpp: 'raysynapse::animation::FaceSetup', file: faces, lists: { range: true },
    skip: Object.fromEntries(['expressions', 'head', 'neck', 'leftEye', 'rightEye', 'jaw', 'blinkLeft', 'blinkRight', 'lookLeft', 'lookRight', 'mouth'].map((name) => [name, 'by name in FaceOptions in src/living.ts'])),
  },
  { name: 'SwingPart', cpp: 'raysynapse::animation::SwingPart', file: swings },
  { name: 'CameraKey', cpp: 'raysynapse::camera::Key', file: shots },
  { name: 'FilmShot', cpp: 'raysynapse::camera::Shot', file: shots, skip: { keys: 'a list beside the other fields of a shot' } },
  {
    name: 'Volume', cpp: 'raysynapse::gpu::Volume', file: volume,
    skip: { id: 'given by the renderer', sources: 'a list of Fire in src/scenery.ts', solids: 'a list of Fire in src/scenery.ts', movers: 'a list of Fire in src/scenery.ts', pattern: 'Fire.pattern in src/scenery.ts', lamps: 'the lights themselves in Fire.lamps' },
  },
  { name: 'VolumeSource', cpp: 'raysynapse::gpu::VolumeSource', file: volume },
  { name: 'VolumeSolid', cpp: 'raysynapse::gpu::VolumeSolid', file: volume },
  { name: 'VolumeMover', cpp: 'raysynapse::gpu::VolumeMover', file: volume },
  { name: 'FlameLook', cpp: 'raysynapse::gpu::FlameLook', file: volume },
  { name: 'SmokeLook', cpp: 'raysynapse::gpu::SmokeLook', file: volume },
  { name: 'VolumeSparks', cpp: 'raysynapse::gpu::VolumeSparks', file: volume },
  { name: 'VolumeState', cpp: 'raysynapse::gpu::VolumeState', file: volume, state: true, skip: { cells: 'for tests' } },
  { name: 'Heights', cpp: 'raysynapse::render::Heights', file: terrain, skip: Object.fromEntries(['columns', 'rows', 'metres', 'codes', 'weights'].map((name) => [name, 'arrays of TerrainOptions in src/scenery.ts'])) },
  { name: 'TerrainSettings', cpp: 'raysynapse::render::TerrainSettings', file: terrain },
  { name: 'TerrainCost', cpp: 'raysynapse::render::TerrainCost', file: terrain, state: true },
  { name: 'DebugStyle', cpp: 'raysynapse::render::DebugStyle', file: shapesOver, skip: { channel: 'a name in DebugOptions in src/debug.ts' } },
  { name: 'DebugDrawStats', cpp: 'raysynapse::render::DebugDrawStats', file: shapesOver, state: true },
  { name: 'StageStats', cpp: 'raysynapse::stage::Stats', file: stage, state: true },
  { name: 'LightStats', cpp: 'raysynapse::render::lights::Stats', file: lights, state: true },
  { name: 'ShadowStats', cpp: 'raysynapse::render::shadows::Stats', file: 'raysynapse/render/shadow-pages.hpp', state: true },
  { name: 'BodyShadeStats', cpp: 'raysynapse::render::shade::Stats', file: 'raysynapse/render/body-shade.hpp', state: true },
  { name: 'TemporalState', cpp: 'raysynapse::gpu::TemporalState', file: pipeline, state: true },
  { name: 'Upscale', cpp: 'raysynapse::gpu::Upscale', file: 'raysynapse/device/upscaling.hpp' },
  { name: 'UpscaleModeSupport', cpp: 'raysynapse::gpu::UpscaleModeSupport', file: 'raysynapse/device/upscaling.hpp', state: true },
  { name: 'UpscaleAvailability', cpp: 'raysynapse::gpu::UpscaleAvailability', file: 'raysynapse/device/upscaling.hpp', state: true, lists: { modes: true } },
  { name: 'UpscaleSupport', cpp: 'raysynapse::gpu::UpscaleSupport', file: 'raysynapse/device/upscaling.hpp', state: true },
  { name: 'UpscaleState', cpp: 'raysynapse::gpu::UpscaleState', file: 'raysynapse/device/upscaling.hpp', state: true },
  { name: 'ReflectionState', cpp: 'raysynapse::gpu::ReflectionState', file: 'raysynapse/device/reflections.hpp', state: true },
  { name: 'OpenSkyState', cpp: 'raysynapse::gpu::OpenSkyState', file: 'raysynapse/device/open-sky.hpp', state: true, skip: { lightAge: 'frames, for tests' } },
  { name: 'SkyLight', cpp: 'raysynapse::render::SkyLight', file: openSky, state: true },
  { name: 'WeatherState', cpp: 'raysynapse::gpu::WeatherState', file: 'raysynapse/device/weather.hpp', state: true },
  { name: 'WeatherNumbers', cpp: 'raysynapse::render::WeatherNumbers', file: weather, state: true },
  { name: 'WeatherClouds', cpp: 'raysynapse::render::WeatherClouds', file: weather, state: true },
  { name: 'OutlineState', cpp: 'raysynapse::gpu::OutlineState', file: 'raysynapse/device/outline.hpp', state: true, skip: { area: 'pixels, for tests' } },
  { name: 'GeometryState', cpp: 'raysynapse::gpu::GeometryState', file: pipeline, state: true },
  { name: 'CullingState', cpp: 'raysynapse::gpu::CullingState', file: pipeline, state: true },
  { name: 'ImageState', cpp: 'raysynapse::stage::ImageState', file: 'raysynapse/stage/images.hpp', state: true },
  { name: 'LightPointState', cpp: 'raysynapse::gpu::LightPointState', file: 'raysynapse/device/light-points.hpp', state: true },
  { name: 'OutputState', cpp: 'raysynapse::gpu::OutputState', file: 'raysynapse/device/output.hpp', state: true },
  { name: 'ExposureReading', cpp: 'raysynapse::gpu::ExposureReading', file: 'raysynapse/device/output.hpp', state: true },
  { name: 'RasterStorage', cpp: 'raysynapse::gpu::RasterStorage', file: pipeline, state: true },
  { name: 'ProgramState', cpp: 'raysynapse::gpu::ProgramState', file: 'raysynapse/device/device.hpp', state: true },
  {
    name: 'TextureStats', cpp: 'raysynapse::gpu::TextureStats', file: 'raysynapse/device/device.hpp', state: true,
    skip: { uploadedMask: 'a bit mask. count and preferredFormat say the same', support: 'the adapter reports it' },
  },
];

// Enums whose C++ name says too little without its namespace.
export const enumNames = { Method: 'LightMethod', Format: 'TextureFormat', Stop: 'LimitStop', Stage: 'SoundStage', Status: 'SoundStatus', Type: 'ActionType' };

// Structs of the pipeline headers that are not options of the package, so that a new one is noticed.
export const otherStructs = {
  [rig]: { Smooth: 'inside a follow camera', Subject: 'the arguments of FollowCamera.update and teleport', Fly: 'a page flies with a camera of its own' },
  [director]: { Frame: 'inside cameras.step' },
  [volume]: { VolumePattern: 'Fire.pattern in src/scenery.ts' },
  [openSky]: { SkyPlace: 'the first argument of Renderer.placeSky', SkyTime: 'the second argument of Renderer.placeSky', SkyBodies: 'Renderer.placeSky writes them into Effects.openSky', SkyChange: 'Renderer.blendSky writes it into Effects.openSky' },
  [weather]: {
    GroundRates: 'Renderer.settleGround takes the usual ones', Flake: 'inside the renderer',
    ScheduleKey: 'a page blends its own numbers over time', Schedule: 'a page blends its own numbers over time', Front: 'a page blends its own numbers over time',
  },
  [terrain]: { TerrainChunk: 'inside Terrain', TerrainHit: 'returned by Terrain.raycast', TerrainScene: 'for a loop without a stage' },
  [levels]: {
    ...Object.fromEntries(['LevelLimits', 'LevelLight', 'LevelCamera', 'LevelModel', 'LevelInfo', 'LevelShot', 'LevelFile', 'Reader'].map((name) => [name, 'inside loadLevel'])),
    LevelProperty: 'a plain value in LevelNode.properties', LevelNode: 'LevelNode in src/scenery.ts', LevelSun: 'Level.sun in src/scenery.ts',
  },
  [shapesOver]: { DebugRecord: 'one line or triangle of DebugTarget.put', DebugLabel: 'DebugWords in src/sheet.ts' },
  'raysynapse/device/field.hpp': {
    FieldProgram: 'field programs', FieldRange: 'field programs', FieldNode: 'field programs', FieldCopy: 'field programs', FieldFrame: 'field programs',
  },
  'raysynapse/device/resolve.hpp': { ResolveTexture: 'custom resolve', ResolveProgram: 'custom resolve', ResolveFrame: 'custom resolve' },
  [pipeline]: {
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
    cpp: 'raysynapse::stage::Stage', file: stage,
    methods: {
      Stage: 'createRenderer', scene: { skip: 'the renderer owns it', overloads: 2 }, policy: skipped('inside the frame loop'),
      detail: { to: 'Renderer.detail', overloads: 2 }, skinning: skipped('inside createRenderer'),
      budget: { to: 'createRenderer budget', overloads: 2 }, images: 'Renderer.stats', textureSupport: skipped('inside the frame loop'), setTextureSupport: skipped('inside the frame loop'),
      reserve: 'Renderer.reserve', load: { to: 'Renderer.load, Renderer.createMesh', overloads: 2 }, unload: 'Model.unload',
      spawn: 'Renderer.spawn', remove: 'SceneObject.remove', alive: 'SceneObject.alive', loaded: 'Model.loaded', visible: 'SceneObject.visible',
      modelOf: 'SceneObject.model', modelName: 'Model.name', clipName: 'Model.clips', objects: 'Renderer.objects', info: 'Renderer.objects', part: skipped('for the C++ inspector'),
      move: 'SceneObject.position, rotation, scale', where: skipped('TypeScript keeps the placement'), tint: 'SceneObject.tint', glow: 'SceneObject.glow', layers: 'SceneObject.layers', outline: 'SceneObject.outline', cutaway: 'SceneObject.cutaway', weathers: 'SceneObject.weathers',
      opacity: 'SceneObject.opacity', parameters: 'SceneObject.parameters', show: { to: 'SceneObject.visible, SceneObject.showPart', overloads: 2 }, reshape: 'Model.reshape',
      materials: 'Model.materials', material: 'Model.material', retexture: 'Model.setTexture', bakeThickness: 'Model.bakeThickness', fitCornea: 'Model.fitCornea', clip: 'SceneObject.play', clips: 'Model.clips',
      shareClips: 'Model.shareClips', fitBodyShade: 'Model.fitBodyShade', bodyShade: skipped('inside the frame loop'), duration: 'Model.duration',
      face: { to: 'SceneObject.face and SceneObject.setFace', overloads: 2 }, swing: { to: 'SceneObject.swing', overloads: 4 }, finish: skipped('raysynapse/animation and SceneObject.pose do it'),
      play: { to: 'SceneObject.play', overloads: 2 }, player: skipped('its calls are on SceneObject'), rig: 'Model.skeleton and Model.joints',
      animated: 'Model.animated', bounds: { to: 'Model.bounds', overloads: 2 }, pick: { to: 'Renderer.pick, Renderer.raycast', overloads: 2 }, update: skipped('inside the frame loop'),
      faces: 'Model.triangles', limbs: 'Model.skeleton', pendingEditBytes: skipped('the frame loop sends edits at once'), sync: skipped('inside the frame loop'), stats: 'Renderer.stats',
    },
  },
  {
    cpp: 'raysynapse::gpu::Pipeline', file: pipeline,
    methods: {
      Pipeline: 'createRenderer', adapter: skipped('the GPUAdapter of the page reports it'), textureStats: 'Renderer.stats', compressionSupport: skipped('inside the frame loop'),
      directSkinning: skipped('the browser package owns an editable Stage with separate skinning output'),
      localMemoryHeadroom: skipped('no browser reports it'), limits: skipped('the page asks for them, up to 1 GB'), compiling: 'Renderer.ready', tracing: skipped('browsers have no ray tracing'), shadowTechnique: skipped('always raster in a browser'), rayShadows: skipped('browsers have no ray tracing'),
      diffuseLight: 'Renderer.stats', diffuseLimited: 'Renderer.stats', lightPoints: 'Renderer.stats', occlusionTraced: 'Renderer.stats', contactShadows: 'Renderer.stats', contactLamps: 'Renderer.stats', diffuseBytes: 'Renderer.stats',
      editable: skipped('always true in the package'), prepareTexture: skipped('inside the frame loop'), resize: 'Renderer.resize', temporalState: 'Renderer.stats', reflectionState: 'Renderer.stats', outlineState: 'Renderer.stats', debugDrawStats: 'Debug.stats', lost: skipped('onError hears it'), loseDevice: skipped('device.destroy() does it'), memory: 'Renderer.memory', layerShown: skipped('effects.finish.layer takes a name'), shows: skipped('effects.finish.layer takes a name'), layerAfter: skipped('effects.finish.layer takes a name'), virtualGeometry: 'Renderer.stats', occlusionCulling: 'Renderer.stats',
      hasScreenReflections: skipped('prepared when a scene needs it'), hasLobes: skipped('prepared when a scene needs it'), hasScatterBlur: skipped('prepared when a scene needs it'), plainLobes: skipped('only the software adapter of Windows'), coatMapsLimited: 'Renderer.stats', scatterMode: 'Renderer.stats', focusBlur: 'Renderer.stats',
      rasterProfile: skipped('inside setQuality'), selectRaster: { skip: 'inside setQuality', overloads: 2 }, selectViews: skipped('inside setQuality'), viewProfile: skipped('inside setQuality'), requestedViews: skipped('inside setQuality'),
      setUpscale: { to: 'Renderer.setUpscale; the package has one canvas and no target overload', overloads: 2 },
      upscaleState: { to: 'Renderer.upscaleState and Renderer.stats.upscale; the package has one canvas and no target overload', overloads: 2 },
      reset: 'Renderer.resetHistory', setTargets: targets, targetStorage: targets, rasterStorage: 'Renderer.stats', present: targets, renderTo: targets,
      setOutput: 'Renderer.output', output: 'Renderer.stats', exposure: { to: 'Renderer.stats', overloads: 2 },
      setHud: skipped('put HTML over the canvas'), setMaterialMaps: skipped('use Model.setTexture'), cacheMaterialMaps: skipped('use Model.setTexture'), selectMaterialMaps: skipped('use Model.setTexture'),
      edit: skipped('inside the frame loop'), setTerrainLayers: 'Renderer.createTerrain', paintTerrainLayers: 'Terrain.paint',
      paint: 'Renderer.paint',
      setIndirectSurfaces: 'Renderer.setIndirectSurfaces', setLights: 'Renderer.addLight', lightStats: 'Renderer.stats', setBodyShade: 'Renderer.bodyShade', bodyShadeStats: 'Renderer.stats',
      setVolumes: 'Renderer.addFire', volumeState: 'Renderer.stats', openSkyState: 'Renderer.stats', weatherState: 'Renderer.stats', programState: 'Renderer.stats',
      setShadowPages: skipped('the package fits the sun cascades'), setSunCascades: 'Renderer.setSunShadows', shadowStats: 'Renderer.stats',
      setTriangleOrder: skipped('cannot be combined with GPU animation'), triangleOrderStats: skipped('cannot be combined with GPU animation'),
      pollField: slang, drawField: slang, draw: 'Renderer.render', capture: skipped('Windows only. Use canvas.toBlob after renderer.render'),
    },
  },
  {
    cpp: 'raysynapse::render::Terrain', file: terrain,
    methods: {
      Terrain: 'Renderer.createTerrain', empty: skipped('createTerrain refuses it'), columns: 'Terrain.columns', rows: 'Terrain.rows', spacing: 'Terrain.spacing', origin: 'Terrain.origin', settings: skipped('the page has what it passed'),
      levels: skipped('inside update'), heights: 'Terrain.heights', height: 'Terrain.height', normal: 'Terrain.normal', raycast: 'Terrain.raycast', edit: 'Terrain.edit', paint: 'Terrain.paint', update: skipped('inside the frame loop'),
      ...Object.fromEntries(['weightBytes', 'attach', 'detach', 'weighted', 'weight', 'chunkVertices', 'chunkIndices', 'chunkTriangles', 'slots', 'vertexBytes', 'indexBytes', 'cpuBytes', 'indices', 'shown', 'pending', 'written', 'chunk', 'position', 'error', 'levelHeight', 'triangle'].map((name) => [name, skipped('for TerrainModel')])), write: { skip: 'for TerrainModel', overloads: 2 },
    },
  },
  { cpp: 'raysynapse::stage::TerrainModel', file: land, methods: { TerrainModel: 'Renderer.createTerrain', model: 'Terrain.model', object: 'Terrain.object', update: skipped('inside the frame loop'), edit: 'Terrain.edit', paint: 'Terrain.paint' } },
  {
    cpp: 'raysynapse::stage::Level', file: levels,
    methods: {
      Level: { to: 'Renderer.loadLevel', overloads: 2 }, build: 'Renderer.loadLevel', built: skipped('loadLevel waits for it'), clear: 'Level.remove', file: skipped('Level.nodes has what it holds'), nodes: 'Level.nodes', lights: 'Level.lights', lightNode: 'LevelNode.light', sun: 'Level.sun',
      cameras: 'Level.cameras', cameraNode: 'Level.cameras', camera: 'Level.view', shots: 'Level.shots', film: 'Level.film', find: 'Level.find', having: 'Level.having', object: 'LevelNode.object', nodeOf: 'Level.nodeOf', models: 'Level.models', placements: skipped('count the nodes with an object'),
    },
  },
  {
    cpp: 'raysynapse::camera::Director', file: director,
    methods: {
      offer: 'Cameras.offer', step: 'Cameras.step', frame: skipped('inside step'), shown: 'Cameras.shown', shake: 'Cameras.shake', live: 'Cameras.live',
      progress: 'Cameras.progress', changed: 'Cameras.changed', pulled: 'Cameras.pulled', room: 'Cameras.room', cut: 'Cameras.cut', why: 'Cameras.why',
    },
  },
  {
    cpp: 'raysynapse::camera::Film', file: shots,
    methods: {
      Film: { to: 'Cameras.film', overloads: 2 }, length: 'Film.length', time: 'Film.time', shot: 'Film.shot', playing: 'Film.playing',
      play: 'Film.play', stop: 'Film.stop', update: 'Film.update', passed: 'Film.passed', state: 'Film.state',
    },
  },
  {
    cpp: 'raysynapse::render::DebugDraw', file: shapesOver,
    methods: {
      frame: skipped('inside the frame loop'), step: 'Debug.step', freeze: 'Debug.frozen', frozen: 'Debug.frozen', enable: 'Debug.enabled', enabled: 'Debug.enabled', clear: 'Debug.clear',
      channel: 'the channel of DebugOptions', show: 'Debug.show', shown: 'Debug.shown', channels: 'Debug.channels',
      line: 'Debug.line', lines: 'Debug.lines', arrow: 'Debug.arrow', ray: 'Debug.ray', cross: 'Debug.cross', axes: 'Debug.axes', grid: 'Debug.grid', triangle: 'Debug.triangle', polygon: 'Debug.polygon', box: 'Debug.box', frustum: 'Debug.frustum',
      arc: 'Debug.arc', circle: 'Debug.circle', plane: 'Debug.plane', sphere: 'Debug.sphere', capsule: 'Debug.capsule', cylinder: 'Debug.cylinder', cone: 'Debug.cone', mesh: 'Debug.mesh', text: 'Debug.text',
      screenLine: 'Debug.screenLine', screenBox: 'Debug.screenBox', screenText: 'Debug.screenText', add: { skip: 'a page has one thread. put takes what another module drew', overloads: 2 },
      take: skipped('inside native/sheet.hpp'), put: 'Debug.put', size: skipped('Debug.stats counts what was drawn'), labelCount: skipped('Debug.stats counts what was drawn'), empty: skipped('Debug.stats counts what was drawn'), build: skipped('inside the frame loop'),
    },
  },
  { cpp: 'raysynapse::camera::Rail', file: shots, methods: { Rail: 'Cameras.rail', length: 'Rail.length', at: 'Rail.at of Cameras.rail', nearest: 'Rail.nearest' } },
  {
    cpp: 'raysynapse::animation::Player', file: 'raysynapse/animation/animation.hpp',
    methods: {
      bind: skipped('inside spawn'), bound: skipped('inside spawn'), boundTo: skipped('inside spawn'), play: 'SceneObject.play', resumeFrom: skipped('for reloading assets in C++'),
      bindPose: skipped('C++ palette playback, the browser scene owns skinning'),
      advance: skipped('inside the frame loop'), drive: 'SceneObject.pose', driven: skipped('the page called pose'), seek: 'SceneObject.seek',
      time: 'SceneObject.time', clip: 'SceneObject.clip', finished: 'SceneObject.finished', looping: skipped('the page said so in play'),
      layer: skipped('raysynapse/animation does it, and SceneObject.pose shows it'), rotate: skipped('raysynapse/animation does it, and SceneObject.pose shows it'),
      morph: skipped('raysynapse/animation does it, and SceneObject.pose shows it'), retimeMorph: skipped('raysynapse/animation does it, and SceneObject.pose shows it'),
      aim: skipped('raysynapse/animation does it, and SceneObject.pose shows it'), reach: skipped('raysynapse/animation does it, and SceneObject.pose shows it'),
      amend: skipped('raysynapse/animation does it, and SceneObject.pose shows it'),
      locals: skipped('SceneObject.joint has the places, and raysynapse/animation the rest'), joints: 'SceneObject.joint', weights: skipped('SceneObject.joint has the places, and raysynapse/animation the rest'),
      writePalette: skipped('inside the frame loop'), skin: skipped('inside the frame loop'), minimum: skipped('use Model.bounds'), maximum: skipped('use Model.bounds'),
    },
  },
  {
    cpp: 'raysynapse::animation::Face', file: faces,
    methods: {
      Face: { to: 'SceneObject.face', overloads: 2 }, set: 'Face.set, by name', clear: 'Face.clear', amount: 'Face.amount', has: 'Face.has, by name', names: 'Face.names', look: 'Face.look', lookAhead: 'Face.lookAhead', looking: 'Face.looking',
      blink: 'Face.blink', mouth: 'Face.mouth', blinking: 'Face.blinking', gaze: 'Face.gaze', speech: { to: 'Face.speech', overloads: 2 }, apply: skipped('inside the frame loop'),
    },
  },
  {
    cpp: 'raysynapse::animation::Swing', file: swings,
    methods: { Swing: { to: 'SceneObject.swing', overloads: 2 }, wind: { to: 'Swing.wind', overloads: 2 }, air: { to: 'Swing.air', overloads: 2 }, rest: 'Swing.rest', chains: 'Swing.chains', apply: skipped('inside the frame loop') },
  },
];

// The sound module, a WebAssembly module of its own. See src/sound.ts and native/sound.cpp.
const sound = 'raysynapse/sound/sound.hpp';
const sounds = {
  enumFiles: ['raysynapse/sound/backend.hpp'],
  constants: [{ name: 'groups', of: 'Group', file: sound }],
  structs: [
    { name: 'Voice', cpp: 'raysynapse::sound::Voice', file: sound, state: true },
    { name: 'Group', cpp: 'raysynapse::sound::Group', file: sound },
    { name: 'Cone', cpp: 'raysynapse::sound::Cone', file: sound },
    {
      name: 'Space', cpp: 'raysynapse::sound::Space', file: sound,
      choices: { curve: { name: 'Falloff', of: 'raysynapse::sound::curves', values: ['natural', 'linear', 'flat'], comment: 'How the volume falls with the distance: half as loud at twice the distance, in a straight line, or not at all up to `reach`.' } },
    },
    { name: 'Room', cpp: 'raysynapse::sound::Room', file: sound },
    { name: 'Zone', cpp: 'raysynapse::sound::Zone', file: sound, listed: true },
    { name: 'Barrier', cpp: 'raysynapse::sound::Barrier', file: sound },
    { name: 'Muffle', cpp: 'raysynapse::sound::Muffle', file: sound },
    { name: 'Duck', cpp: 'raysynapse::sound::Duck', file: sound },
    { name: 'Part', cpp: 'raysynapse::sound::Part', file: sound, listed: true },
    { name: 'Limit', cpp: 'raysynapse::sound::Limit', file: sound },
    { name: 'Play', cpp: 'raysynapse::sound::Play', file: sound },
    { name: 'Vary', cpp: 'raysynapse::sound::Vary', file: sound },
    { name: 'Curve', cpp: 'raysynapse::sound::Curve', file: sound },
    { name: 'Loop', cpp: 'raysynapse::sound::Loop', file: sound, listed: true },
    { name: 'Layer', cpp: 'raysynapse::sound::Layer', file: sound },
    { name: 'Music', cpp: 'raysynapse::sound::Music', file: sound },
    { name: 'Change', cpp: 'raysynapse::sound::Change', file: sound },
    { name: 'Listener', cpp: 'raysynapse::sound::Listener', file: sound },
    { name: 'Config', cpp: 'raysynapse::sound::Config', file: sound, skip: { output: 'a mixer without speakers is for C++ tests' } },
    { name: 'Info', cpp: 'raysynapse::sound::Info', file: sound, state: true },
    { name: 'State', cpp: 'raysynapse::sound::State', file: sound, state: true },
    { name: 'Heard', cpp: 'raysynapse::sound::Heard', file: sound, state: true },
    { name: 'Problem', cpp: 'raysynapse::sound::Problem', file: sound, state: true },
  ],
  otherStructs: { [sound]: { Sound: 'TypeScript plays by name' } },
  classes: [
    {
      cpp: 'raysynapse::sound::Mixer', file: sound,
      methods: {
        Mixer: { to: 'createSounds', overloads: 2 }, load: { to: 'Sounds.load', overloads: 2 }, unload: 'Sounds.unload', reload: skipped('a page has no folder. Load the name again'),
        info: 'Sounds.info', ready: 'Sounds.ready', play: { to: 'Sounds.play', overloads: 2 }, vary: 'Sounds.vary', drive: { to: 'Sounds.drive', overloads: 2 },
        stop: { to: 'Sounds.stop', overloads: 2 }, pause: { to: 'Sounds.pause', overloads: 2 }, resume: { to: 'Sounds.resume', overloads: 2 },
        volume: { to: 'Sounds.volume', overloads: 3 }, pitch: 'Sounds.pitch', treble: { to: 'Sounds.treble', overloads: 2 },
        music: { to: 'Sounds.music', overloads: 2 }, stopMusic: 'Sounds.stopMusic', layer: 'Sounds.layer', beat: 'Sounds.beat', mouth: 'Sounds.mouth', move: { to: 'Sounds.move', overloads: 2 }, playing: 'Sounds.playing',
        group: 'Sounds.group', duck: 'Sounds.duck', hold: 'Sounds.hold', save: { to: 'Sounds.save', overloads: 2 }, blend: 'Sounds.blend', level: 'Sounds.level', measure: 'Sounds.measure',
        limit: { to: 'Sounds.limit', overloads: 3 }, priority: 'Sounds.priority', listen: { to: 'Sounds.listen', overloads: 2 }, headphones: 'Sounds.headphones',
        rooms: { to: 'Sounds.rooms', overloads: 2 }, walls: 'Sounds.walls', restart: 'Sounds.restart', update: 'Sounds.update',
        state: 'Sounds.state', problems: 'Sounds.problems', voices: 'Sounds.voices', why: 'Sounds.why', json: 'Sounds.json',
      },
    },
  ],
};

// The input module, one more of its own. See src/input.ts and native/input.cpp.
const input = 'raysynapse/input/input.hpp', shape = 'raysynapse/input/shape.hpp', controls = 'raysynapse/input/controls.cpp';
const inputs = {
  given: true, // Structs for the options of a call, though none has a list.
  alsoEnums: ['Type', 'Source'],
  names: [
    { name: 'Key', comment: 'A key by its place, as `KeyboardEvent.code` names it. `KeyW` is above `KeyS` on every layout.', file: 'raysynapse/input/keys.hpp', find: /auto keys = std::to_array<KeyInfo>\(\{([\s\S]*?)\n\}\);/, each: /\{Key::\w+, "(\w+)"/g },
    { name: 'MouseControl', comment: 'Buttons, the wheel, and how far the mouse moved: `move` while the game holds it and `drag` with a button down.', file: controls, find: /mouseNames\[\]\{([^}]*)\}/, prefix: 'Mouse.' },
    { name: 'PadControl', comment: 'The parts of a gamepad by their place, because makers print different letters on them. `south` is A, Cross or B.', file: controls, find: /padNames\[\]\{([^}]*)\}/, prefix: 'Pad.' },
    { name: 'TouchControl', comment: 'A tap of the picture, a finger that drags it, and what the page draws: an element with `data-input="Touch.stick"` is a stick.', file: controls, find: /touchNames\[\]\{([^}]*)\}/, prefix: 'Touch.' },
  ],
  structs: [
    { name: 'DeviceInfo', cpp: 'raysynapse::input::DeviceInfo', file: input, state: true, skip: { id: 'a number in TypeScript. See src/input.ts' } },
    { name: 'Contact', cpp: 'raysynapse::input::Contact', file: input, state: true },
    { name: 'Rumble', cpp: 'raysynapse::input::Rumble', file: input },
    { name: 'StickShape', cpp: 'raysynapse::input::StickShape', file: shape },
    { name: 'PressPoints', cpp: 'raysynapse::input::PressPoints', file: shape },
    { name: 'Settings', cpp: 'raysynapse::input::Settings', file: input },
  ],
  otherStructs: {
    [input]: {
      Device: 'a number in TypeScript', Event: 'Happening in src/input.ts', Window: 'createDevices takes the canvas', Id: 'actions and sets have names in TypeScript',
      Action: 'ActionInput in src/input.ts, by name', Prompt: 'in src/input.ts, with the control as text', Change: 'in src/input.ts, with the controls as text',
    },
  },
  classes: [
    {
      cpp: 'raysynapse::input::Devices', file: input,
      methods: {
        Devices: { to: 'createDevices', overloads: 2 }, poll: 'Devices.poll', advance: 'Devices.advance', now: 'Devices.now', events: 'Devices.events', list: 'Devices.list', find: 'Devices.find',
        keyboard: 'Devices.keyboard', mouse: 'Devices.mouse', touch: 'Devices.touch', connect: 'Devices.connect', disconnect: 'Devices.disconnect', post: { to: 'Devices.post', overloads: 2 },
        focusLost: 'Devices.focusLost', capture: 'Devices.capture', captured: 'Devices.captured', pointer: 'Devices.pointer', contacts: 'Devices.contacts', rumble: 'Devices.rumble', stopRumble: 'Devices.stopRumble',
        pressed: 'Devices.pressed', record: 'Devices.record', recordingFull: 'Devices.recordingFull', recording: 'Devices.recording', play: 'Devices.play', stop: 'Devices.stop', playing: 'Devices.playing', interrupted: 'Devices.interrupted', label: 'Devices.label',
        write: skipped('a page has text fields'), writing: skipped('a page has text fields'), typed: skipped('a page has text fields'), use: skipped('a page prevents the default itself'),
      },
    },
    {
      cpp: 'raysynapse::input::State', file: input,
      methods: {
        pressed: 'State.pressed', presses: 'State.presses', down: 'State.down', released: 'State.released', cancelled: 'State.cancelled', heldFor: 'State.heldFor', longPressed: 'State.longPressed', longPress: 'State.longPress',
        tapped: 'State.tapped', doubleTapped: 'State.doubleTapped', repeated: 'State.repeated', take: 'State.take', axis: 'State.axis', stick: 'State.stick', look: 'State.look', change: 'State.change', navigate: 'State.navigate', now: 'State.now',
      },
    },
    {
      cpp: 'raysynapse::input::Actions', file: input,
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
const store = 'raysynapse/save/store.hpp', choices = 'raysynapse/save/settings.hpp', byHand = 'in src/save.ts';
const saves = {
  structs: [],
  otherStructs: {
    [store]: { Parts: byHand, Store: byHand, Result: byHand, Picture: byHand, Facts: byHand, Entry: byHand, Loaded: byHand },
    [choices]: { Settings: byHand },
  },
  classes: [
    {
      cpp: 'raysynapse::save::Parts', file: store,
      methods: { put: 'Parts.put', get: 'Parts.get', packed: { ...skipped('bytes of your own are a Uint8Array in put'), overloads: 2 }, has: 'Parts.has', remove: 'Parts.remove', names: 'Parts.names', empty: skipped('names.length tells it'), clear: skipped('make new ones with Saves.parts') },
    },
    {
      cpp: 'raysynapse::save::Store', file: store,
      methods: {
        Store: { to: 'openSaves', overloads: 1 }, save: 'Saves.save', autosave: 'Saves.autosave', load: 'Saves.load', list: 'Saves.list', remove: 'Saves.remove', restore: 'Saves.restore', removeAll: 'Saves.removeAll',
        take: 'Saves.take', give: 'Saves.give', update: skipped('Saves calls it while something is under way'), finish: skipped('a page cannot wait, and Saves goes on by itself'), leave: skipped('the page calls it when it is hidden'),
        busy: 'Saves.busy', sinceSave: 'Saves.sinceSave', folder: skipped('a browser has none'), persistent: 'Saves.persistent',
      },
    },
    {
      cpp: 'raysynapse::save::Settings', file: choices,
      methods: {
        Settings: 'openSettings', get: { to: 'Settings.get', overloads: 3 }, set: 'Settings.set', has: 'Settings.has', remove: 'Settings.remove', clear: 'Settings.clear', names: 'Settings.names',
        update: skipped('Settings writes by itself after a change'), write: 'Settings.write', json: { to: 'Settings.json and Settings.replace', overloads: 2 }, problems: 'Settings.problems',
      },
    },
  ],
};

// The navigation module. See src/navigation.ts and native/navigation.cpp.
const navigation = 'raysynapse/navigation/navigation.hpp', crowd = 'raysynapse/navigation/crowd.hpp', inScript = 'in src/navigation.ts';
const space = 'raysynapse/navigation/volume.hpp', flocks = 'raysynapse/navigation/flock.hpp'; // See src/volume.ts.
const ground = {
  given: true,
  alsoEnums: ['Is', 'Doing', 'Why'],
  structs: [
    { name: 'Body', cpp: 'raysynapse::navigation::Body', file: navigation },
    { name: 'Settings', cpp: 'raysynapse::navigation::Settings', file: navigation, skip: { threads: 'a browser has none, and update() builds the ground' } },
    { name: 'Who', cpp: 'raysynapse::navigation::Who', file: navigation, skip: { price: 'a list of any length in src/navigation.ts' } },
    { name: 'Reach', cpp: 'raysynapse::navigation::Reach', file: navigation },
    { name: 'LinkSettings', cpp: 'raysynapse::navigation::LinkSettings', file: navigation, skip: { fromOn: 'LinkOptions in src/navigation.ts has it', toOn: 'LinkOptions in src/navigation.ts has it' } },
    { name: 'Stats', cpp: 'raysynapse::navigation::Stats', file: navigation, state: true },
    { name: 'AgentSettings', cpp: 'raysynapse::navigation::AgentSettings', file: crowd, skip: { who: 'AgentOptions in src/navigation.ts has it', on: 'AgentOptions in src/navigation.ts has it' } },
    { name: 'Go', cpp: 'raysynapse::navigation::Go', file: crowd, skip: { on: 'GoOptions in src/navigation.ts has it' } },
    { name: 'CrowdSettings', cpp: 'raysynapse::navigation::CrowdSettings', file: crowd },
    { name: 'Picture', cpp: 'raysynapse::navigation::Picture', file: navigation },
    { name: 'Room', cpp: 'raysynapse::navigation::Room', file: space },
    { name: 'VolumeSettings', cpp: 'raysynapse::navigation::VolumeSettings', file: space },
    { name: 'VolumeStats', cpp: 'raysynapse::navigation::VolumeStats', file: space, state: true },
    { name: 'FlyerSettings', cpp: 'raysynapse::navigation::FlyerSettings', file: flocks },
    { name: 'FlockSettings', cpp: 'raysynapse::navigation::FlockSettings', file: flocks },
  ],
  otherStructs: {
    [navigation]: {
      Pose: 'position and rotation in Place', Triangles: 'Mesh in src/navigation.ts', Shape: inScript, Handle: inScript, Spot: inScript, Corner: inScript, Path: inScript, Hit: inScript, Refused: inScript, Report: inScript, Area: inScript,
    },
    [crowd]: { Agent: 'a class in src/navigation.ts', Crossing: inScript },
    [space]: { Route: 'in src/volume.ts' },
    [flocks]: { Flyer: 'a class in src/volume.ts' },
  },
  classes: [
    {
      cpp: 'raysynapse::navigation::Map', file: navigation,
      methods: {
        Map: { to: 'createMap', overloads: 2 }, add: 'NavigationMap.add', remove: { to: 'NavigationMap.remove', overloads: 6 }, update: 'NavigationMap.update', finish: 'NavigationMap.finish', bake: 'NavigationMap.bake', load: 'NavigationMap.load',
        stream: 'NavigationMap.stream', unload: 'NavigationMap.unload', loaded: 'NavigationMap.loaded', bakeOverview: 'NavigationMap.bakeOverview', loadOverview: 'NavigationMap.loadOverview',
        platform: 'NavigationMap.platform', drive: 'NavigationMap.drive', pose: 'NavigationMap.pose', now: 'NavigationMap.now',
        block: 'NavigationMap.block', mark: 'NavigationMap.mark', door: 'NavigationMap.door', open: { to: 'NavigationMap.open', overloads: 2 }, isOpen: 'NavigationMap.isOpen', link: 'NavigationMap.link',
        save: 'NavigationMap.save', restore: 'NavigationMap.restore', nearest: 'NavigationMap.nearest', path: 'NavigationMap.path', find: 'NavigationMap.find', take: 'NavigationMap.find', forget: skipped('an answer that nobody waits for costs one search'),
        fresh: 'NavigationMap.fresh', reaches: 'NavigationMap.reaches', line: 'NavigationMap.line', wall: 'NavigationMap.wall', slide: 'NavigationMap.slide', random: { to: 'NavigationMap.random and NavigationMap.randomNear', overloads: 2 },
        settings: skipped('the page gave them'), id: 'NavigationMap.id', stats: 'NavigationMap.stats', problems: 'NavigationMap.problems', draw: 'NavigationMap.draw',
      },
    },
    {
      cpp: 'raysynapse::navigation::Crowd', file: crowd,
      methods: {
        Crowd: { to: 'NavigationMap.crowd', overloads: 2 }, add: 'Crowd.add', remove: 'Agent.remove', change: 'Agent.change', go: { to: 'Agent.go and Crowd.go', overloads: 2 }, follow: 'Agent.follow', stop: 'Agent.stop', place: 'Agent.place',
        update: 'Crowd.update', moved: 'Agent.moved', look: 'Crowd.look', agents: 'Crowd.agents', state: 'the fields of Agent', crossings: 'Crowd.crossings', waiting: 'Crowd.waiting', finish: 'Agent.finish', abort: 'Agent.abort',
        draw: 'Crowd.draw', save: 'Crowd.save', restore: 'Crowd.restore', id: skipped('Crowd.agent takes the number alone'),
      },
    },
    {
      cpp: 'raysynapse::navigation::Volume', file: space,
      methods: {
        Volume: { to: 'NavigationMap.volume', overloads: 2 }, path: 'Volume.path', find: 'Volume.find', take: 'Volume.find', forget: skipped('an answer that nobody waits for costs one search'), fresh: 'Volume.fresh', reaches: 'Volume.reaches', nearest: 'Volume.nearest',
        line: 'Volume.line', slide: 'Volume.slide', random: 'Volume.random', bake: 'Volume.bake', load: 'Volume.load', stream: 'Volume.stream', unload: 'Volume.unload', settings: skipped('the page gave them'), id: skipped('only tickets need it'), stats: 'Volume.stats', draw: 'Volume.draw',
      },
    },
    {
      cpp: 'raysynapse::navigation::Flock', file: flocks,
      methods: {
        Flock: { to: 'Volume.flock', overloads: 2 }, add: 'Flock.add', remove: 'Flyer.remove', change: 'Flyer.change', go: { to: 'Flyer.go and Flock.go', overloads: 2 }, follow: 'Flyer.follow', stop: 'Flyer.stop', place: 'Flyer.place',
        update: 'Flock.update', moved: 'Flyer.moved', flyers: 'Flock.flyers', state: 'the fields of Flyer', draw: 'Flock.draw', save: 'Flock.save', restore: 'Flock.restore', id: skipped('Flock.flyer takes the number alone'),
      },
    },
  ],
};

// The physics module. See src/physics.ts and native/physics.cpp.
const bodies = 'raysynapse/physics/physics.hpp', shapes = 'raysynapse/physics/shapes.hpp', walker = 'raysynapse/physics/character.hpp', wheeled = 'raysynapse/physics/vehicle.hpp', breaking = 'raysynapse/physics/breakable.hpp', wet = 'raysynapse/physics/water.hpp', doll = 'raysynapse/physics/ragdoll.hpp';
const here = 'in src/physics.ts', moves = skipped('a script does not move objects');
const physics = {
  given: true,
  alsoEnums: ['Motion', 'State'],
  enumFiles: ['raysynapse/render/debug-draw.hpp'],
  rename: { Type: 'VehicleType', State: 'RagdollState' },
  numbered: { Id: 'id', 'std::optional<Id>': 'maybe', Layers: 'layers' }, // Materials and layers have names in TypeScript.
  structs: [
    { name: 'Material', cpp: 'raysynapse::physics::Material', file: bodies, listed: true, skip: { id: 'its place in the list, or MaterialOptions in src/physics.ts' } },
    { name: 'Layer', cpp: 'raysynapse::physics::Layer', file: bodies, listed: true, skip: { id: 'its place in the list, or LayerOptions in src/physics.ts', ignores: 'names in LayerOptions in src/physics.ts' } },
    { name: 'Settings', cpp: 'raysynapse::physics::Settings', file: bodies, skip: { materials: 'WorldOptions in src/physics.ts has them', layers: 'WorldOptions in src/physics.ts has them', threads: 'the package runs in one thread' } },
    { name: 'BodySettings', cpp: 'raysynapse::physics::BodySettings', file: bodies, skip: { at: 'position in BodyOptions in src/physics.ts', turn: 'rotation in BodyOptions in src/physics.ts' } },
    { name: 'Filter', cpp: 'raysynapse::physics::Filter', file: bodies, skip: { ignore: 'Question in src/physics.ts has it' } },
    { name: 'Spring', cpp: 'raysynapse::physics::Spring', file: bodies },
    { name: 'JointSettings', cpp: 'raysynapse::physics::JointSettings', file: bodies },
    { name: 'Pin', cpp: 'raysynapse::physics::Pin', file: bodies },
    { name: 'Hinge', cpp: 'raysynapse::physics::Hinge', file: bodies },
    { name: 'Slider', cpp: 'raysynapse::physics::Slider', file: bodies },
    { name: 'Rope', cpp: 'raysynapse::physics::Rope', file: bodies },
    { name: 'Limb', cpp: 'raysynapse::physics::Limb', file: bodies },
    { name: 'Stats', cpp: 'raysynapse::physics::Stats', file: bodies, state: true },
    { name: 'Picture', cpp: 'raysynapse::physics::Picture', file: bodies, skip: { chosen: 'PictureOptions in src/physics.ts has it', channel: 'a name in PictureOptions in src/physics.ts' } },
    { name: 'CharacterSettings', cpp: 'raysynapse::physics::CharacterSettings', file: walker, skip: { at: 'position in CharacterOptions in src/physics.ts' } },
    { name: 'Wheel', cpp: 'raysynapse::physics::Wheel', file: wheeled },
    { name: 'VehicleSettings', cpp: 'raysynapse::physics::VehicleSettings', file: wheeled },
    { name: 'BreakSettings', cpp: 'raysynapse::physics::BreakSettings', file: breaking },
    { name: 'WaterSettings', cpp: 'raysynapse::physics::WaterSettings', file: wet, skip: { waves: 'a function in WaterOptions in src/physics.ts' } },
    { name: 'RagdollPart', cpp: 'raysynapse::physics::RagdollPart', file: doll, listed: true },
    { name: 'RagdollSettings', cpp: 'raysynapse::physics::RagdollSettings', file: doll, skip: { owner: 'RagdollOptions in src/physics.ts has it' } },
  ],
  otherStructs: {
    [bodies]: {
      Full: 'an error with the code budget', Body: 'a class in src/physics.ts', New: 'the entries of World.addAll', Contact: here, Visit: here, Moved: here, Layers: 'a list of names', Hit: here, Joint: 'a class in src/physics.ts', Weld: 'has no settings',
    },
    [shapes]: { Id: 'a name in TypeScript', Pose: 'position and rotation in Place', Part: 'the parts of a Shape' },
    [walker]: { Ground: here },
    [wheeled]: {},
    [breaking]: { Piece: here, Bond: here, Thing: 'a class in src/physics.ts', Broke: here },
    [wet]: { Splash: here },
    [doll]: {},
  },
  classes: [
    {
      cpp: 'raysynapse::physics::Shape', file: shapes,
      methods: { Shape: 'World.shape', solid: 'Shape.solid', volume: 'Shape.volume', minimum: 'Shape.minimum', maximum: 'Shape.maximum', triangles: 'Shape.triangles', scaled: 'Shape.scaled', moved: 'Shape.moved', balanced: 'Shape.balanced', 'operator bool': skipped('a Shape in TypeScript is never empty') },
    },
    {
      cpp: 'raysynapse::physics::Save', file: bodies,
      methods: { Save: { to: 'World.save and World.load', overloads: 2 }, bytes: 'Save.bytes', 'operator bool': skipped('a Save in TypeScript is never empty') },
    },
    {
      cpp: 'raysynapse::physics::World', file: bodies,
      methods: {
        World: { to: 'createWorld', overloads: 2 }, add: { to: 'World.add and World.addAll', overloads: 2 }, remove: { to: 'Body.remove, World.removeAll and Joint.remove', overloads: 3 }, alive: { to: 'Body.alive and Joint.alive', overloads: 2 },
        tag: { to: 'Body.tag and Joint.tag', overloads: 2 }, shape: { to: 'Body.shape', overloads: 2 }, motion: { to: 'Body.motion', overloads: 2 }, mass: 'Body.mass', where: 'Body.position and Body.rotation', exact: 'Body.exact',
        velocity: { to: 'Body.velocity', overloads: 2 }, velocityAt: 'Body.velocityAt', spin: { to: 'Body.spin', overloads: 2 }, centre: 'Body.centre', awake: 'Body.awake', place: 'Body.place', drive: 'Body.drive',
        push: { to: 'Body.push', overloads: 2 }, force: { to: 'Body.force', overloads: 2 }, torque: 'Body.torque', gravity: { to: 'Body.gravity and World.gravity', overloads: 3 }, layer: { to: 'Body.layer', overloads: 2 }, material: { to: 'Body.material', overloads: 2 },
        belt: 'Body.belt', wake: { to: 'Body.wake and World.wake', overloads: 2 }, sleep: 'Body.sleep', blast: 'World.blast', shift: 'World.shift', origin: 'World.origin', update: { to: 'World.update', overloads: 2 }, step: 'World.step', tick: 'World.tick', steps: 'World.steps',
        save: 'World.save', load: 'World.load', bodies: 'World.bodies', mine: { to: 'World.body and World.joint', overloads: 2 }, moved: 'World.moved', contacts: 'World.contacts', visits: 'World.visits', broken: 'World.broken', inside: 'Body.inside', touching: 'Body.touching',
        ray: 'World.ray', through: 'World.through', sweep: 'World.sweep', overlap: 'World.overlap', join: { to: 'World.join', overloads: 6 }, ignore: 'Body.ignore', value: 'Joint.value', motor: 'Joint.motor', aim: { to: 'Joint.aim', overloads: 2 },
        draw: { to: 'World.draw', overloads: 2 }, watch: 'World.watch', stats: 'World.stats', problems: 'World.problems', settings: skipped('the page gave them'),
      },
    },
    {
      cpp: 'raysynapse::physics::Character', file: walker,
      methods: {
        Character: { to: 'World.character', overloads: 2 }, move: 'Character.move', jump: 'Character.jump', cut: 'Character.cut', crouch: 'Character.crouch', fly: 'Character.fly', push: 'Character.push', place: 'Character.place', settings: { to: 'Character.change', overloads: 2 },
        where: 'Character.position', exact: 'Character.exact', velocity: 'Character.velocity', walking: 'Character.walking', grounded: 'Character.grounded', ground: 'Character.ground', airborne: 'Character.airborne', jumped: 'Character.jumped', landed: 'Character.landed',
        turned: 'Character.turned', crouched: 'Character.crouched', height: 'Character.height', body: 'Character.body', draw: 'Character.draw',
      },
    },
    {
      cpp: 'raysynapse::physics::Vehicle', file: wheeled,
      methods: {
        Vehicle: { to: 'World.vehicle', overloads: 2 }, drive: 'Vehicle.drive', gear: { to: 'Vehicle.shift and Vehicle.gear', overloads: 2 }, wheels: 'Vehicle.wheels', wheel: 'Vehicle.wheels', speed: 'Vehicle.speed', turns: 'Vehicle.turns', throttle: 'Vehicle.throttle', grounded: 'Vehicle.grounded',
        toppled: 'Vehicle.toppled', right: 'Vehicle.right', body: 'Vehicle.body', settings: { to: 'Vehicle.change', overloads: 2 }, draw: 'Vehicle.draw',
      },
    },
    { cpp: 'raysynapse::physics::Cracks', file: breaking, methods: { Cracks: { to: 'World.cracks', overloads: 3 }, pieces: 'Cracks.pieces', bonds: 'Cracks.bonds', whole: 'Cracks.whole', 'operator bool': skipped('Cracks in TypeScript are never empty') } },
    {
      cpp: 'raysynapse::physics::Breakables', file: breaking,
      methods: {
        Breakables: { to: 'World.breakables', overloads: 2 }, add: 'Breakables.add', remove: 'Thing.remove', update: 'Breakables.update', hit: 'Breakables.hit', blast: 'Breakables.blast', broke: 'Breakables.broke', alive: 'Thing.alive', whole: 'Thing.whole', body: 'Thing.body', where: 'Thing.place',
        size: 'Thing.size', part: 'Breakables.part', loose: 'Breakables.loose', world: skipped('the page made it with that world'), draw: 'Breakables.draw', save: 'Breakables.save', load: 'Breakables.load', know: 'Breakables.know',
      },
    },
    {
      cpp: 'raysynapse::physics::Water', file: wet,
      methods: { Water: { to: 'World.water', overloads: 2 }, level: 'Water.level', flow: 'Water.flow', surface: 'Water.surface', depth: 'Water.depth', seconds: 'Water.seconds', splashes: 'Water.splashes', inside: 'Water.inside', settings: skipped('the page gave them'), draw: 'Water.draw' },
    },
    {
      cpp: 'raysynapse::physics::Ragdoll', file: doll,
      methods: {
        Ragdoll: { to: 'World.ragdoll', overloads: 2 }, 'operator=': moves, animation: 'Ragdoll.play and Ragdoll.pose', place: { to: 'Ragdoll.place', overloads: 2 }, limp: 'Ragdoll.limp', muscles: 'Ragdoll.muscles', hit: 'Ragdoll.hit', push: 'Ragdoll.push', rested: 'Ragdoll.rested', faceUp: 'Ragdoll.faceUp',
        rise: 'Ragdoll.rise', update: 'Ragdoll.update', locals: 'Ragdoll.show', weights: 'Ragdoll.show', where: 'Ragdoll.position and Ragdoll.rotation', show: 'Ragdoll.show', save: 'Ragdoll.save', load: 'Ragdoll.load', state: 'Ragdoll.state', parts: 'Ragdoll.parts', body: 'Ragdoll.bodies',
        pose: skipped('its body has a place'), part: 'Ragdoll.part',
      },
    },
  ],
};

// The animation module. See src/animation.ts and native/animation.cpp.
const graph = 'raysynapse/animation/graph.hpp';
const animations = {
  given: true,
  rename: { Kind: 'ParameterKind', Is: 'Test' },
  structs: ['Parameter', 'Sample', 'State', 'Condition', 'Transition', 'Mask', 'Layer', 'Marker', 'Limb', 'Look', 'Description'].map((name) => ({ name, cpp: `raysynapse::animation::graph::${name}`, file: graph })),
  otherStructs: { [graph]: { Event: 'AnimationEvent in src/animation.ts', RootMotion: 'in src/animation.ts' } },
  classes: [
    {
      cpp: 'raysynapse::animation::Graph', file: graph,
      methods: { Graph: 'createGraph', rig: 'Graph.model', parameter: 'Animator.set takes the name', layer: 'Graph.layers', state: 'Animator.state', limb: 'Animator.reach takes the name', look: 'Animator.look takes the name', layers: 'Graph.layers', limbs: skipped('the page gave them'), looks: skipped('the page gave them'), stateName: 'Animator.state', weights: 'Graph.weights' },
    },
    {
      cpp: 'raysynapse::animation::Animator', file: graph,
      methods: {
        Animator: 'Graph.animator', bind: 'Animator.bind', graph: 'Animator.graph', set: { to: 'Animator.set', overloads: 8 }, trigger: { to: 'Animator.trigger', overloads: 2 }, reset: { to: 'Animator.reset', overloads: 2 }, get: 'Animator.get',
        reverseEvents: 'Animator.reverseEvents', reach: 'Animator.reach', look: 'Animator.look', update: 'Animator.update', solve: 'Animator.solve', apply: 'Animator.apply', locals: 'Animator.joints', weights: 'Animator.weights',
        rootMotion: 'Animator.rootMotion', events: 'Animator.events', droppedEvents: 'Animator.droppedEvents', state: 'Animator.state', phase: 'Animator.phase', transitioning: 'Animator.transitioning',
      },
    },
  ],
};

// The particles module. See src/particles.ts and native/particles.cpp.
const air = 'raysynapse/render/weather.hpp', world = 'raysynapse/render/fx-runtime.hpp', curves = 'raysynapse/render/fx-curves.hpp', marks = 'raysynapse/render/fx.hpp', ribbon = 'raysynapse/render/trail.hpp', contact = 'raysynapse/render/fx-contact.hpp';
const ownDraw = 'the module has its own draw', byGame = 'the page has a World of its own for each effect';
const dots = {
  given: true,
  alsoEnums: ['Trigger'],
  structs: [
    { name: 'Atlas', cpp: 'raysynapse::render::weather::Atlas', file: air },
    { name: 'Fade', cpp: 'raysynapse::render::weather::Fade', file: air },
    { name: 'PlumeKey', cpp: 'raysynapse::render::weather::Key', file: air },
    { name: 'Shelter', cpp: 'raysynapse::render::weather::Box', file: air, listed: true },
    { name: 'FieldSettings', cpp: 'raysynapse::render::weather::Field', file: air },
    { name: 'PlumeSettings', cpp: 'raysynapse::render::weather::Plume', file: air, lists: { keys: 'keyCount' } },
    { name: 'ParticleSpec', cpp: 'raysynapse::render::fx::ParticleSpec', file: world },
    { name: 'EmitterSettings', cpp: 'raysynapse::render::fx::Emitter', file: world },
    { name: 'Child', cpp: 'raysynapse::render::fx::Child', file: world, listed: true },
    { name: 'LifetimeKey', cpp: 'raysynapse::render::fx::LifetimeKey', file: curves, listed: true },
    { name: 'Look', cpp: 'package::Look', file: 'packages/raysynapse/native/look.hpp' },
    { name: 'TrailSettings', cpp: 'raysynapse::render::fx::TrailView', file: ribbon, skip: { eye: 'the camera of the renderer', seconds: 'Particles.time', node: ownDraw, material: ownDraw } },
    { name: 'DecalSpec', cpp: 'raysynapse::render::fx::DecalSpec', file: marks, skip: { box: 'DecalOptions in src/particles.ts has it', material: ownDraw, node: ownDraw } },
  ],
  otherStructs: {
    [air]: {
      Sprite: 'inside the module', Fog: 'the renderer has fog', Glow: 'Plume.glow', View: 'the camera of the renderer', Shade: 'nearFade in SpriteOptions', Written: 'Sprites.drawn and Sprites.dropped', Layer: ownDraw, Stage: 'inside the module', Policy: ownDraw, FogConstants: 'the renderer has fog',
    },
    [world]: {
      Source: 'in src/particles.ts', Start: 'EmitterStart in src/particles.ts', Burst: 'the arguments of Effect.burst', Handle: 'Emitter in src/particles.ts', ParticleEvent: 'in src/particles.ts', EmitterView: 'the fields of Emitter', Particle: 'inside the module',
      Limits: 'EffectOptions in src/particles.ts has them', Statistics: 'Effect.stats',
    },
    [contact]: { Triangle: 'nine numbers each in Effect.collide', Response: 'the arguments of Effect.collide' },
  },
  classes: [
    {
      cpp: 'raysynapse::render::fx::World', file: world,
      methods: {
        requiredBytes: 'Effect.stats', World: { to: 'Particles.effect', overloads: 3 }, play: 'Effect.play', alive: 'Emitter.alive', inspect: 'the fields of Emitter', setWind: 'Emitter.wind', setCollider: 'Effect.collide',
        setMovingCollider: skipped('Effect.collide each time what moves stands still'), setSampledCollider: { ...skipped('Effect.collide each time what moves stands still'), overloads: 2 }, setCurve: 'the curve of Particles.effect', appearance: 'inside the module', setChain: 'the chain of Particles.effect',
        setEnabled: 'Emitter.enabled', attach: 'Emitter.move', restart: 'Emitter.restart', stop: 'Emitter.stop', emit: { to: 'Effect.burst', overloads: 2 }, burst: 'Emitter.burst', pause: { to: 'Particles.paused and Emitter.paused', overloads: 2 }, paused: 'Particles.paused', tick: skipped('Particles.time'),
        particles: skipped('the module draws them'), events: 'Effect.events', stats: 'Effect.stats', advance: 'Particles.update', replayTo: skipped('a fresh effect with the same seed and steps gives the same'), step: skipped('Particles.update while it is not paused'),
      },
    },
    {
      cpp: 'raysynapse::render::fx::Trail', file: ribbon,
      methods: { Trail: 'Particles.trail', clear: 'Trail.clear', size: 'Trail.length', capacity: 'the capacity of Particles.trail', push: 'Trail.push', build: 'Particles.update' },
    },
  ],
};

// The WebAssembly modules of the package, each with its own table of options.
export const modules = { options: { structs, classes, otherStructs, enumFiles: ['raysynapse/render/texture-format.hpp', 'raysynapse/device/picture-layers.hpp'] }, sound: sounds, input: inputs, save: saves, navigation: ground, physics, animation: animations, particles: dots };
