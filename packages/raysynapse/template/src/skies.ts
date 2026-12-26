// Fifteen skies with their weather, ready to use and yours to change: the same as in the C++ starter.
//   show(renderer, skies.fairWeather);
//   blend(renderer, skies.fairWeather, skies.downpour, t); // In each frame, with t from 0 to 1 over some minutes.
//   // Clouds, rain and lightning stand still without this in the loop:
//   renderer.effects.openSky.time = renderer.effects.weather.seconds = clock += seconds;
// Lengths are metres, rain is millimetres an hour, wind is metres a second toward world X and Z.
import type { Input, Renderer, SkyLook, SkyMood, SkyTier } from 'raysynapse';

export interface Sky extends SkyMood {
  /** For automatic exposure, in photographic stops: +1 is twice as bright. It keeps snow white, which a meter takes for grey. */
  readonly stops?: number;
  /** The meter goes no farther than this EV100, so that a night stays dark. */
  readonly darkest?: number;
}

const { PI, asin, cos, exp, hypot, max, min, sin } = Math;
/** From 0 to 1 without a jerk at either end. */
const smooth = (x: number): number => { const at = min(1, max(0, x)); return at * at * (3 - 2 * at); };
/** Degrees above the horizon, and around from -Z toward +X. */
export const toward = (height: number, around: number): [number, number, number] => {
  const up = height * PI / 180, turn = around * PI / 180;
  return [cos(up) * sin(turn), sin(up), -cos(up) * cos(turn)];
};
/** Stops that keep so many millimetres of water, fallen as snow, white. */
const snowExposure = (water: number): number => 1.3 * (1 - exp(-water / 4));

/** Eyes lose colours in the dark and what is left looks blue. This goes farther than nature, as films do. */
const blueNight: Input<SkyLook> = { nightColor: [0.4, 1, 1.45], nightVision: 0.8, nightLight: 3, galaxy: 3 };

export const skies = {
  /** Open worlds, flying, sport: the view goes as far as it can. */
  clearDay: { sky: { sun: toward(48, 115) }, stops: 1.7 },
  /** The day to start with. For exploring, towns and farms. */
  fairWeather: {
    sky: { sun: toward(42, 110), clouds: { cover: 0.32, thickness: 700 }, highClouds: { cirrus: 0.15 } },
    weather: { temperature: 21, wind: [4, 1] },
    stops: 1.8,
  },
  /** Summer heat and adventure. Big clouds say that something is coming. */
  towers: {
    sky: { sun: toward(33, 105), clouds: { cover: 0.35, thickness: 5000, size: 0.8, groups: 0.85 } },
    weather: { temperature: 26, humidity: 0.65, visibility: 50000, wind: [4, 2] },
    stops: 1.8,
  },
  /** The way home, the end of a chapter. */
  brokenEvening: {
    sky: { sun: toward(5, 25), clouds: { cover: 0.5, heaps: 0.6, thickness: 800, height: 1700 }, highClouds: { ripples: 0.3, cirrus: 0.3 } },
    weather: { temperature: 16, humidity: 0.6, visibility: 60000, wind: [5, 2] },
    stops: 1.3,
  },
  /** Soft light without hard shadows. For cities, stealth and calm scenes. */
  overcast: {
    sky: { sun: toward(35, 60), clouds: { cover: 1, heaps: 0, height: 1000, thickness: 600 } },
    weather: { temperature: 12, humidity: 0.75, visibility: 25000, wind: [4, 1] },
    stops: 1.9,
  },
  /** Things turn for the better. Look away from the sun for the rainbow. */
  sunShower: {
    sky: { sun: toward(15, 180), clouds: { cover: 0.4, thickness: 2500, size: 1, rain: 15 } },
    weather: { temperature: 15, humidity: 0.7, visibility: 80000, precipitation: 0.6, wind: [5, 2] },
    ground: { wetness: 0.7, puddles: 0.3 },
    stops: 1.7,
  },
  /** Chases, escapes, bad news. It hides what is far. */
  downpour: {
    sky: { sun: toward(35, 60), clouds: { ragged: 0.6 } },
    weather: { temperature: 14, humidity: 0.9, visibility: 30000, precipitation: 15, wind: [7, 2], gustiness: 0.3 },
    ground: { wetness: 1, puddles: 1 },
    stops: 1.5,
  },
  /** A threat on its way, for sailing or before a great fight. The storm stands 19 km from the middle of the world toward -Z and the wind brings it. Move storms[0] to where your player looks, and blend to a downpour when it arrives. */
  thunderstorm: {
    sky: { sun: toward(10, 120), clouds: { cover: 0.3, thickness: 1500, storms: [{ x: -2000, z: -19000, radius: 6000, rain: 60, flashes: 8 }] } },
    weather: { temperature: 19, humidity: 0.7, visibility: 60000, wind: [1, 9], gustiness: 0.35 },
    stops: 1.4,
  },
  /** Quiet winter: villages, holidays, tracks in fresh snow. */
  snowfall: {
    sky: { sun: toward(18, 60) },
    weather: { temperature: -3, humidity: 0.9, visibility: 8000, precipitation: 1.2, wind: [1.5, 0.5], gustiness: 0.15 },
    ground: { snowWater: 12 },
    stops: 1.6 + snowExposure(12),
  },
  /** Survival. Nobody sees farther than a few hundred metres. */
  blizzard: {
    sky: { sun: toward(15, 60) },
    weather: { temperature: -9, humidity: 0.88, visibility: 2500, precipitation: 2.5, wind: [16, 4], gustiness: 0.35 },
    ground: { snowWater: 40 },
    stops: 1.6 + snowExposure(40),
  },
  /** Secrets and beginnings: hunting, fishing, old ruins. `fogTop` is 3 m above the world Y of the meadow or the water that the mist lies on. */
  mistAtDawn: {
    sky: { sun: toward(3, 40), highClouds: { cirrus: 0.25 } },
    weather: { temperature: 6, humidity: 0.97, visibility: 6000, fog: 0.015, fogTop: 3, fogFalloff: 2, wind: [0.6, 0.2], gustiness: 0.1 },
    ground: { wetness: 0.3 },
    stops: 1.1,
  },
  /** Deserts, races, a world after its end. The sun is a pale disc and hills are flat shapes. Five times the dust hides them. */
  dust: {
    sky: { sun: toward(20, 12) },
    weather: { temperature: 34, humidity: 0.12, visibility: 60000, dust: 0.00018, wind: [13, 4], gustiness: 0.35 },
    ground: { dustCover: 0.6 },
    stops: 1.5,
  },
  /** Camp fires, stars, a quiet talk. Lamps and windows stand out. No moon. The milky way stands in the south. */
  deepBlueNight: {
    sky: { sun: toward(-40, 60), moon: toward(-30, 240), starTurn: 4.9, stars: 6, look: blueNight, air: { visibility: 150000 } },
    weather: { temperature: 8 },
    darkest: -9.1,
  },
  /** Stealth and ghosts, with enough light to play by. Sun and moon stand opposite each other: a full moon. */
  moonlitClouds: {
    sky: { sun: toward(-40, 160), moon: toward(35, 340), stars: 6, clouds: { cover: 0.4, thickness: 700 }, look: blueNight },
    weather: { temperature: 10, wind: [5, 2] },
    darkest: -5.8,
  },
  /** A title screen, a farewell, the last picture. */
  highCloudsAtSunset: {
    sky: { sun: toward(-1.5, 15), highClouds: { ripples: 0.6, ripplesHeight: 8000, ripplesDensity: 4, cirrus: 0.5 } },
    weather: { temperature: 15, visibility: 80000, wind: [3, 1] },
    stops: 0.1,
  },
} satisfies Record<string, Sky>;

// A real night is a million times darker than a day, and any lamp of your game would outshine it. This makes it 3000 times
// brighter, more and more while the sun goes from 4 to 14 degrees below the horizon.
function finish({ effects: { exposure, openSky } }: Renderer, stops: number, darkest: number): void {
  [exposure.compensation, exposure.minimum] = [stops, darkest];
  const [x, y, z] = openSky.sun, part = smooth((-asin(y / hypot(x, y, z)) * 180 / PI - 4) / 10), times = 2 ** (11.5 * part);
  openSky.moonlight *= times;
  openSky.stars *= times;
  openSky.look.nightLight *= times;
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

/** Go from one sky to another. Call it in each frame of the change, with `t` from 0 to 1 over some minutes. */
export function blend(renderer: Renderer, from: Sky, to: Sky, t: number, tier: SkyTier = 'medium'): void {
  // Clouds close before it rains and open after the rain has stopped.
  const before = from.weather?.precipitation ?? 0, after = to.weather?.precipitation ?? 0, same = before === after;
  const early = smooth(same ? t : t / 0.6), late = smooth(same ? t : (t - 0.4) / 0.6), rises = after > before, sky = rises ? early : late;
  const mix = (a: number, b: number): number => a + (b - a) * sky;
  renderer.effects.openSky.tier = tier;
  renderer.blendSky(from, to, sky, rises ? late : early);
  finish(renderer, mix(from.stops ?? 0, to.stops ?? 0), mix(from.darkest ?? -6, to.darkest ?? -6));
}
