// SPDX-License-Identifier: MIT
// Single source of truth for game.json validation rules and game.schema.json generation.
// Both import.mjs and examples/starter/template/game.schema.json derive from GAME_RULES.

export const GAME_RULES = Object.freeze({
  modelPattern: '^[^/\\\\:\\t\\r\\n]+\\.(?:[gG][lL][bB]|[gG][lL][tT][fF]|[vV][rR][mM]|[fF][bB][xX]|[oO][bB][jJ]|[sS][tT][lL]|[pP][lL][yY]|[uU][sS][dD][aAcCzZ]?)$',
  levelPattern: '^[^/\\\\:\\t\\r\\n]+\\.[gG][lL][bB]$',
  actionPattern: '^[A-Za-z0-9_-]{1,32}$',
  singleLinePattern: '^[^\\t\\r\\n]+$',
  size: { min: 0.01, max: 1000, default: 1.6 },
  sky: { min: 0, max: 1, default: [0.3, 0.45, 0.7] },
  sunToward: { default: [0.5, 1, 0.45] },
  sunLight: { min: 0, max: 1000, default: [3.4, 3.1, 2.7] },
  at: { min: -10000, max: 10000, default: [0, 0, 0] },
  turn: { min: -36000, max: 36000, default: 0 },
  colour: { min: 0, max: 1 },
  roughness: { min: 0, max: 1 },
  metallic: { min: 0, max: 1 },
  glow: { min: 0, max: 65504 },
  wetting: ['automatic', 'sealed', 'porous', 'foliage'], // In the order of raysynapse::render::Wetting.
  textAt: { min: 0, max: 10000 },
  textSize: { min: 4, max: 400, default: 20 },
  textWhen: ['always', 'wide', 'narrow'],
  textWhenDefault: 'always',
  topKeys: ['$schema', 'player', 'level', 'scene', 'materials', 'text'],
  playerKeys: ['model', 'actions', 'size'],
  sceneKeys: ['sky', 'sun', 'objects'],
  sunKeys: ['toward', 'light'],
  objectKeys: ['model', 'at', 'turn', 'size'],
  materialKeys: ['colour', 'roughness', 'metallic', 'glow', 'wetting'],
  textKeys: ['words', 'at', 'size', 'when'],
});

const vec3 = (min, max, description, def) => ({
  type: 'array',
  description,
  ...(def !== undefined ? { default: def } : {}),
  minItems: 3,
  maxItems: 3,
  items: {
    type: 'number',
    ...(min !== undefined ? { minimum: min } : {}),
    ...(max !== undefined ? { maximum: max } : {}),
  },
});

export function buildGameSchema() {
  const R = GAME_RULES;
  return {
    $schema: 'https://json-schema.org/draft/2020-12/schema',
    $id: 'https://raysynapse.com/schemas/game.schema.json',
    title: 'RaySynapse game.json',
    description: 'Declarative player, scene, material overrides and HUD text for a RaySynapse starter game.',
    type: 'object',
    additionalProperties: false,
    required: ['player'],
    properties: {
      $schema: {
        type: 'string',
        description: 'Optional path or URL to game.schema.json for editor and agent validation.',
      },
      player: {
        type: 'object',
        description: 'The controllable player model in models/ and its named animation actions.',
        additionalProperties: false,
        required: ['model'],
        properties: {
          model: {
            type: 'string',
            pattern: R.modelPattern,
            description: 'File name of a model in models/ that the player controls, for example robot.glb. Also .gltf, .vrm, .fbx, .obj, .stl, .ply and .usdz.',
          },
          actions: {
            type: 'object',
            description: 'Map of game action names (letters, digits, - and _) to exact glTF clip names.',
            default: {},
            additionalProperties: false,
            patternProperties: {
              [R.actionPattern]: {
                type: 'string',
                minLength: 1,
                description: 'Exact clip name in the player model.',
              },
            },
          },
          size: {
            type: 'number',
            minimum: R.size.min,
            maximum: R.size.max,
            default: R.size.default,
            description: 'Longest dimension of the player model in metres.',
          },
        },
      },
      level: {
        type: 'string',
        pattern: R.levelPattern,
        description: 'File name of a .glb level in levels/: scenery, lights, cameras and a node with the custom property spawn = "player". See docs/levels.md.',
      },
      scene: {
        type: 'object',
        description: 'Sky colour, sun direction and brightness, and placed scenery objects.',
        additionalProperties: false,
        default: { sky: R.sky.default, sun: { toward: R.sunToward.default, light: R.sunLight.default }, objects: [] },
        properties: {
          sky: vec3(R.sky.min, R.sky.max, 'Background sky RGB colour, each channel from 0 to 1.', R.sky.default),
          sun: {
            type: 'object',
            description: 'Directional sunlight settings.',
            additionalProperties: false,
            default: { toward: R.sunToward.default, light: R.sunLight.default },
            properties: {
              toward: {
                type: 'array',
                description: 'Direction vector [x, y, z] from the ground up toward the sun (y must be > 0, length > 0.001).',
                default: R.sunToward.default,
                minItems: 3,
                maxItems: 3,
                prefixItems: [
                  { type: 'number' },
                  { type: 'number', exclusiveMinimum: 0 },
                  { type: 'number' },
                ],
                items: false,
              },
              light: vec3(R.sunLight.min, R.sunLight.max, 'Sun RGB radiance from 0 to 1000.', R.sunLight.default),
            },
          },
          objects: {
            type: 'array',
            description: 'Scenery placements using the models in models/.',
            default: [],
            items: {
              type: 'object',
              additionalProperties: false,
              required: ['model'],
              properties: {
                model: {
                  type: 'string',
                  pattern: R.modelPattern,
                  description: 'File name of a model in models/.',
                },
                at: vec3(R.at.min, R.at.max, 'World position [x, y, z] in metres (right, up, toward camera).', R.at.default),
                turn: {
                  type: 'number',
                  minimum: R.turn.min,
                  maximum: R.turn.max,
                  default: R.turn.default,
                  description: 'Rotation around the vertical Y axis in degrees.',
                },
                size: {
                  type: 'number',
                  minimum: R.size.min,
                  maximum: R.size.max,
                  default: R.size.default,
                  description: 'Longest dimension of this placed model in metres.',
                },
              },
            },
          },
        },
      },
      materials: {
        type: 'object',
        description: 'Per-model, per-material value overrides keyed by model file name then material name.',
        default: {},
        additionalProperties: false,
        patternProperties: {
          [R.modelPattern]: {
            type: 'object',
            description: 'Material overrides keyed by exact material name from the model.',
            additionalProperties: false,
            patternProperties: {
              [R.singleLinePattern]: {
                type: 'object',
                additionalProperties: false,
                properties: {
                  colour: {
                    type: 'array',
                    description: 'Base colour RGB or RGBA with channels from 0 to 1.',
                    minItems: 3,
                    maxItems: 4,
                    items: { type: 'number', minimum: R.colour.min, maximum: R.colour.max },
                  },
                  roughness: {
                    type: 'number',
                    minimum: R.roughness.min,
                    maximum: R.roughness.max,
                    description: 'Surface roughness from 0 (mirror) to 1 (matte).',
                  },
                  metallic: {
                    type: 'number',
                    minimum: R.metallic.min,
                    maximum: R.metallic.max,
                    description: 'Metallic factor from 0 (dielectric) to 1 (metal).',
                  },
                  glow: vec3(R.glow.min, R.glow.max, 'Emissive RGB radiance from 0 to 65504.'),
                  wetting: {
                    type: 'string',
                    enum: R.wetting,
                    description: 'How rain changes it: by its roughness ("automatic"), takes no water in ("sealed"), takes water in ("porous") or leaves and grass ("foliage").',
                  },
                },
              },
            },
          },
        },
      },
      text: {
        type: 'array',
        description: 'HUD text lines drawn in virtual coordinates of a 720-unit-tall window.',
        default: [],
        items: {
          type: 'object',
          additionalProperties: false,
          required: ['words', 'at'],
          properties: {
            words: {
              type: 'string',
              minLength: 1,
              pattern: R.singleLinePattern,
              description: 'Single line of UTF-8 text (no tabs or newlines).',
            },
            at: {
              type: 'array',
              description: 'Screen offset [x, y] right and down from top-left in 720-tall virtual units.',
              minItems: 2,
              maxItems: 2,
              items: { type: 'number', minimum: R.textAt.min, maximum: R.textAt.max },
            },
            size: {
              type: 'number',
              minimum: R.textSize.min,
              maximum: R.textSize.max,
              default: R.textSize.default,
              description: 'Font height in 720-tall virtual units.',
            },
            when: {
              type: 'string',
              enum: R.textWhen,
              default: R.textWhenDefault,
              description: 'Show always, only in landscape ("wide"), or only in portrait ("narrow").',
            },
          },
        },
      },
    },
  };
}
