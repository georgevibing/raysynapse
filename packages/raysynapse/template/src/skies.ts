// Seventeen sky and weather presets, the same as in the C++ starter.
//   const renderer = await createRenderer({ canvas, ...settings(looks.afternoon), sky: undefined, pipeline: { openSky: true, weather: true } });
//   show(renderer, skies.fairWeather);
//   blend(renderer, skies.fairWeather, skies.downpour, t); // In each frame, with t from 0 to 1 over 20 seconds or more.
//   // Clouds, rain and lightning move only with this line in the loop:
//   renderer.effects.openSky.time = renderer.effects.weather.seconds = clock += seconds;
// Lengths are metres, rain is millimetres an hour, wind is metres a second toward world X and Z.
import type { Input, Renderer, SkyLook, SkyMood, SkyTier } from 'raysynapse';

export interface Sky extends SkyMood {
  /** Compensation of the automatic exposure in photographic stops: +1 doubles the brightness. It keeps snow white instead of middle grey. */
  readonly stops?: number;
  /** Lower limit of the meter in EV100, which keeps nights dark. */
  readonly darkest?: number;
}

const { PI, abs, acos, asin, cos, exp, hypot, max, min, sin } = Math;
/** Smoothstep: zero slope at 0 and 1. */
const smooth = (x: number): number => { const at = min(1, max(0, x)); return at * at * (3 - 2 * at); };
/** Unit vector from the elevation above the horizon and the azimuth from -Z toward +X, both in degrees. */
export const toward = (height: number, around: number): [number, number, number] => {
  const up = height * PI / 180, turn = around * PI / 180;
  return [cos(up) * sin(turn), sin(up), -cos(up) * cos(turn)];
};
/** Exposure compensation that keeps snow white, from its water equivalent in millimetres. */
const snowExposure = (water: number): number => 1.3 * (1 - exp(-water / 4));

/** Blue shift of night vision (Purkinje effect), exaggerated as in films. */
const blueNight: Input<SkyLook> = { nightColor: [0.4, 1, 1.45], nightVision: 0.8, nightLight: 3, galaxy: 3 };

export const skies = {
  /** Cloudless day with a clear view into the distance. */
  clearDay: { sky: { sun: toward(48, 115) }, stops: 1.7 },
  /** Day with scattered low clouds. The default choice. */
  fairWeather: {
    sky: { sun: toward(42, 110), clouds: { cover: 0.32, thickness: 700 }, highClouds: { cirrus: 0.15 } },
    weather: { temperature: 21, wind: [4, 1] },
    stops: 1.8,
  },
  /** Towering cumulus clouds in warm weather. */
  towers: {
    sky: { sun: toward(33, 105), clouds: { cover: 0.35, thickness: 5000, size: 0.8, groups: 0.85 } },
    weather: { temperature: 26, humidity: 0.65, visibility: 50000, wind: [4, 2] },
    stops: 1.8,
  },
  /** Low sun under broken clouds. */
  brokenEvening: {
    sky: { sun: toward(5, 25), clouds: { cover: 0.5, heaps: 0.6, thickness: 800, height: 1700 }, highClouds: { ripples: 0.3, cirrus: 0.3 } },
    weather: { temperature: 16, humidity: 0.6, visibility: 60000, wind: [5, 2] },
    stops: 1.3,
  },
  /** Closed cloud layer: diffuse light without hard shadows. */
  overcast: {
    sky: { sun: toward(35, 60), clouds: { cover: 1, heaps: 0, height: 1000, thickness: 600 } },
    weather: { temperature: 12, humidity: 0.75, visibility: 25000, wind: [4, 1] },
    stops: 1.9,
  },
  /** Light rain with a low sun. A rainbow appears opposite the sun. */
  sunShower: {
    sky: { sun: toward(15, 180), clouds: { cover: 0.4, thickness: 2500, size: 1, rain: 15 } },
    weather: { temperature: 15, humidity: 0.7, visibility: 80000, precipitation: 0.6, wind: [5, 2] },
    ground: { wetness: 0.7, puddles: 0.3 },
    stops: 1.7,
  },
  /** Heavy rain that hides distant objects. */
  downpour: {
    sky: { sun: toward(35, 60), clouds: { height: 400, heaps: 0.2, ragged: 1, thickness: 6000 }, look: { cloudContrast: 0.08 } },
    weather: { temperature: 14, humidity: 0.9, visibility: 60000, precipitation: 15, wind: [7, 2], gustiness: 0.3 },
    ground: { wetness: 1, puddles: 1 },
    stops: 0.9,
  },
  /** Distant thunderstorm, 26 km from the world origin toward -Z, with its anvil across the view. storms[0] holds its position. To let it arrive, turn the wind toward the player and blend to a downpour. */
  thunderstorm: {
    sky: { sun: toward(10, 120), clouds: { cover: 0.12, thickness: 900, size: 0.3, storms: [{ x: -7500, z: -25000, radius: 6000, age: 0.6, anvil: 50000, rain: 60, flashes: 8 }] } },
    weather: { temperature: 19, humidity: 0.7, visibility: 60000, wind: [9, -3], gustiness: 0.35 },
    stops: 1.4,
  },
  /** The thunderstorm just after sunset: the tower and the anvil are sunlit, the land is in shade. */
  stormAtDusk: {
    sky: { sun: toward(-0.5, 230), clouds: { cover: 0.12, thickness: 900, size: 0.3, storms: [{ x: -7500, z: -25000, radius: 6000, age: 0.6, anvil: 50000, rain: 60, flashes: 8 }] } },
    weather: { temperature: 19, humidity: 0.7, visibility: 80000, wind: [9, -3], gustiness: 0.35 },
    stops: 1,
  },
  /** Light snowfall on snow-covered ground. */
  snowfall: {
    sky: { sun: toward(18, 60), clouds: { height: 350, heaps: 0.2, ragged: 1, thickness: 4000 }, look: { cloudContrast: 0.05 } },
    weather: { temperature: -3, humidity: 0.9, visibility: 60000, precipitation: 0.8, wind: [1.5, 0.5], gustiness: 0.15 },
    ground: { snowWater: 12 },
    stops: 1.2 + snowExposure(12),
  },
  /** Snowstorm with a visibility of a few hundred metres. */
  blizzard: {
    sky: { sun: toward(15, 60) },
    weather: { temperature: -9, humidity: 0.88, visibility: 2500, precipitation: 2.5, wind: [16, 4], gustiness: 0.35 },
    ground: { snowWater: 40 },
    stops: 1.6 + snowExposure(40),
  },
  /** Shallow fog at sunrise. `fogTop` is 3 m above the world Y of the meadow or the water below the fog. */
  mistAtDawn: {
    sky: { sun: toward(3, 40), highClouds: { cirrus: 0.25 }, air: { hazeSize: 4 } },
    weather: { temperature: 6, humidity: 0.97, visibility: 6000, fog: 0.015, fogTop: 3, fogFalloff: 2, wind: [0.6, 0.2], gustiness: 0.1 },
    ground: { wetness: 0.3 },
    stops: 1.1,
  },
  /** Dust storm: a pale sun disc and hills without shading. Five times the dust hides the hills. */
  dust: {
    sky: { sun: toward(20, 12) },
    weather: { temperature: 34, humidity: 0.12, visibility: 60000, dust: 0.00018, wind: [13, 4], gustiness: 0.35 },
    ground: { dustCover: 0.6 },
    stops: 1.5,
  },
  /** Moonless night with a strong blue grade, in which lamps and windows stand out. The Milky Way is in the south. */
  deepBlueNight: {
    sky: { sun: toward(-40, 60), moon: toward(-30, 240), starTurn: 4.9, stars: 6, look: blueNight, air: { visibility: 150000 } },
    weather: { temperature: 8 },
    darkest: -9.1,
  },
  /** Moonless night with a bright Milky Way, as in a long-exposure photograph. */
  brightGalaxy: {
    sky: { sun: toward(-40, 60), moon: toward(-30, 240), starTurn: 4.9, stars: 10, look: { nightLight: 0.6, galaxy: 3.6, starGlow: 2, starColor: 1.4, galaxyContrast: 1.2 }, air: { visibility: 200000 } },
    weather: { temperature: 5 },
    darkest: -9.1,
  },
  /** Full moon with scattered clouds, bright enough for play. Sun and moon are in opposite directions. */
  moonlitClouds: {
    sky: { sun: toward(-40, 160), moon: toward(35, 340), stars: 6, clouds: { cover: 0.4, thickness: 700 }, look: blueNight },
    weather: { temperature: 10, wind: [5, 2] },
    darkest: -5.8,
  },
  /** High clouds lit from below, just after sunset. */
  highCloudsAtSunset: {
    sky: { sun: toward(-1.5, 15), highClouds: { ripples: 0.6, ripplesHeight: 8000, ripplesDensity: 4, cirrus: 0.5 } },
    weather: { temperature: 15, visibility: 80000, wind: [3, 1] },
    stops: 0.1,
  },
} satisfies Record<string, Sky>;

type Direction = NonNullable<NonNullable<Sky['sky']>['sun']>;
/** Normalises a direction. */
const unit = (way: Direction): [number, number, number] => {
  const [x, y, z] = 'x' in way ? [way.x, way.y, way.z] : way, length = hypot(x, y, z);
  return [x / length, y / length, z / length];
};
/** Elevation of the sun above the horizon in degrees. The default is the sun of a sky without one. */
const height = (sun: Direction = [0.45, 0.8, 0.4]): number => asin(unit(sun)[1]) * 180 / PI;
/** Progress from night to day: 0 with the sun 8 degrees or more below the horizon, 1 at or above the horizon. */
const dawn = (sun?: Direction): number => smooth(1 + height(sun) / 8);
/** From one direction to another along the shorter arc. */
const turned = (from: Direction, to: Direction, share: number): [number, number, number] => {
  const a = unit(from), b = unit(to), angle = acos(min(1, max(-1, a[0] * b[0] + a[1] * b[1] + a[2] * b[2])));
  if (angle < 1e-4 || angle > PI - 1e-4) return share < 0.5 ? a : b;
  const [p, q] = [sin((1 - share) * angle) / sin(angle), sin(share * angle) / sin(angle)];
  return [a[0] * p + b[0] * q, a[1] * p + b[1] * q, a[2] * p + b[2] * q];
};
/** Direction of the moon in a sky without one. */
const noMoon: Direction = [-0.45, -0.8, -0.4];

// A real night is about a million times darker than a day, and any lamp of a scene would outshine it. This raises the
// light of the night by up to 2^11.5 (about 3000), growing while the sun goes from 3 to 8 degrees below the horizon,
// where dusk has a similar brightness. The renderer fades `nightLight` in between 6 and 13 degrees; `late` compensates
// for that.
function finish({ effects: { exposure, openSky } }: Renderer, stops: number, darkest: number): void {
  [exposure.compensation, exposure.minimum] = [stops, darkest];
  const below = -height(openSky.sun), lift = smooth((below - 3) / 5), times = 2 ** (11.5 * lift);
  const late = 1 + (1 / max(0.1, smooth((sin(below * PI / 180) - 0.1) / 0.13)) - 1) * lift;
  openSky.moonlight *= times;
  openSky.stars *= times;
  openSky.look.nightLight *= times * late;
}

/** Change to a sky while the game runs. */
export function show(renderer: Renderer, { sky, weather = {}, ground = {}, stops = 0, darkest = -6 }: Sky, tier: SkyTier = 'medium'): void {
  const { effects } = renderer, { time } = effects.openSky, { seconds } = effects.weather;
  effects.openSky = { ...sky, tier, time };
  effects.weather = { ...weather, seconds };
  effects.groundWater = ground;
  renderer.skyFollowsWeather = true; // Adds the clouds that rain and snow need.
  finish(renderer, stops, darkest);
}

/** Interpolate two skies. Call it in each frame of the change, with `t` from 0 to 1 over 20 seconds or more. */
export function blend(renderer: Renderer, from: Sky, to: Sky, t: number, tier: SkyTier = 'medium'): void {
  // Rain starts after the middle of the change and stops before its clouds are gone. The sky already changes the clouds
  // evenly, so their share stays linear.
  const more = (to.weather?.precipitation ?? 0) - (from.weather?.precipitation ?? 0), part = (start: number, end: number): number => min(1, max(0, (t - start) / (end - start)));
  const sky = more > 0 ? part(0, 0.85) : more < 0 ? part(0.15, 1) : part(0, 1), fall = smooth(more > 0 ? part(0.55, 1) : more < 0 ? part(0, 0.45) : part(0, 1));
  const mix = (a: number, b: number): number => a + (b - a) * sky;
  renderer.effects.openSky.tier = tier;
  renderer.blendSky(from, to, sky, fall);
  // Across sunrise or sunset the moon keeps its direction, and so its phase, while the sun is down. It moves by day,
  // when its light is negligible.
  const now = height(renderer.effects.openSky.sun), [first, last] = [height(from.sky?.sun), height(to.sky?.sun)];
  if (first > 0 !== last > 0) renderer.effects.openSky.moon = turned(from.sky?.moon ?? noMoon, to.sky?.moon ?? noMoon, last > 0 ? smooth(now / last) : 1 - smooth(now / first));
  // The night exposure limit follows the height of the sun, not time. Otherwise the end of a night would be black.
  const night = dawn(from.sky?.sun), way = dawn(to.sky?.sun) - night, light = abs(way) > 0.01 ? min(1, max(0, (dawn(renderer.effects.openSky.sun) - night) / way)) : sky;
  const [dark, bright] = [from.darkest ?? -6, to.darkest ?? -6];
  finish(renderer, mix(from.stops ?? 0, to.stops ?? 0), dark + (bright - dark) * light);
}
