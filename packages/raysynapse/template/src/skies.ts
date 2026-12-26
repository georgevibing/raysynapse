// Fifteen skies with their weather, ready to use and yours to change: the same as in the C++ starter.
//   show(renderer, skies.fairWeather);
//   // Clouds, rain and lightning stand still without this in the loop:
//   renderer.effects.openSky.time = renderer.effects.weather.seconds = clock += seconds;
// Lengths are metres, rain is millimetres an hour, wind is metres a second toward world X and Z.
import type { GroundWater, Input, OpenSky, Renderer, SkyLook, SkyTier, Weather } from 'raysynapse';

export interface Sky {
  readonly sky: Input<OpenSky>;
  readonly weather?: Input<Weather>;
  /** Of ground that has had this weather for a while. */
  readonly ground?: Input<GroundWater>;
  /** For automatic exposure, in photographic stops: +1 is twice as bright. It keeps snow white, which a meter takes for grey. */
  readonly stops?: number;
  /** The meter goes no farther than this EV100, so that a night stays dark. */
  readonly darkest?: number;
}

const { PI, asin, cos, exp, hypot, max, min, sin } = Math;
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
  clearDay: { sky: { sun: toward(48, 115) }, stops: 0.8 },
  fairWeather: {
    sky: { sun: toward(42, 110), clouds: { cover: 0.32, thickness: 700 }, highClouds: { cirrus: 0.15 } },
    weather: { temperature: 21, wind: [4, 1] },
    stops: 0.8,
  },
  towers: {
    sky: { sun: toward(33, 105), clouds: { cover: 0.35, thickness: 5000, size: 0.8, groups: 0.85 } },
    weather: { temperature: 26, humidity: 0.65, visibility: 50000, wind: [4, 2] },
    stops: 1,
  },
  brokenEvening: {
    sky: { sun: toward(5, 25), clouds: { cover: 0.5, heaps: 0.6, thickness: 800, height: 1700 }, highClouds: { ripples: 0.3, cirrus: 0.3 } },
    weather: { temperature: 16, humidity: 0.6, visibility: 60000, wind: [5, 2] },
    stops: 0.5,
  },
  overcast: {
    sky: { sun: toward(35, 60), clouds: { cover: 1, heaps: 0, height: 1000, thickness: 600 } },
    weather: { temperature: 12, humidity: 0.75, visibility: 25000, wind: [4, 1] },
    stops: 1,
  },
  /** Look away from the sun for the rainbow. */
  sunShower: {
    sky: { sun: toward(25, 180), clouds: { cover: 0.5, heaps: 0.4, thickness: 1200 } },
    weather: { temperature: 15, humidity: 0.8, visibility: 40000, precipitation: 5, wind: [5, 2] },
    ground: { wetness: 1, puddles: 0.5 },
    stops: 0.8,
  },
  downpour: {
    sky: { sun: toward(35, 60) },
    weather: { temperature: 14, humidity: 0.93, visibility: 8000, precipitation: 40, wind: [7, 2], gustiness: 0.3 },
    ground: { wetness: 1, puddles: 1 },
    stops: 0.5,
  },
  thunderstorm: {
    sky: { sun: toward(20, 120) },
    weather: { temperature: 19, humidity: 0.85, visibility: 15000, precipitation: 30, wind: [10, 4], gustiness: 0.45, flashRate: 8 },
    ground: { wetness: 1, puddles: 1 },
    stops: 0.2,
  },
  snowfall: {
    sky: { sun: toward(18, 60) },
    weather: { temperature: -3, humidity: 0.9, visibility: 8000, precipitation: 1.2, wind: [1.5, 0.5], gustiness: 0.15 },
    ground: { snowWater: 12 },
    stops: 0.8 + snowExposure(12),
  },
  blizzard: {
    sky: { sun: toward(15, 60) },
    weather: { temperature: -9, humidity: 0.88, visibility: 1200, precipitation: 4, wind: [16, 4], gustiness: 0.35 },
    ground: { snowWater: 40 },
    stops: 0.8 + snowExposure(40),
  },
  /** `fogTop` is 3 m above the world Y of the meadow or the water that the mist lies on. */
  mistAtDawn: {
    sky: { sun: toward(3, 40), highClouds: { cirrus: 0.25 } },
    weather: { temperature: 6, humidity: 0.97, visibility: 6000, fog: 0.015, fogTop: 3, fogFalloff: 2, wind: [0.6, 0.2], gustiness: 0.1 },
    ground: { wetness: 0.3 },
    stops: 0.3,
  },
  dust: {
    sky: { sun: toward(38, 60) },
    weather: { temperature: 34, humidity: 0.12, visibility: 8000, dust: 0.004, wind: [13, 4], gustiness: 0.35 },
    ground: { dustCover: 0.6 },
    stops: 0.6,
  },
  /** No moon. The milky way stands in the south. */
  deepBlueNight: {
    sky: { sun: toward(-40, 60), moon: toward(-30, 240), starTurn: 4.9, stars: 6, look: blueNight, air: { visibility: 150000 } },
    weather: { temperature: 8 },
    darkest: -8.5,
  },
  /** Sun and moon stand opposite each other: a full moon. */
  moonlitClouds: {
    sky: { sun: toward(-40, 160), moon: toward(35, 340), stars: 6, clouds: { cover: 0.4, thickness: 700 }, look: blueNight },
    weather: { temperature: 10, wind: [5, 2] },
    darkest: -5.5,
  },
  highCloudsAtSunset: {
    sky: { sun: toward(-1.5, 15), highClouds: { ripples: 0.6, ripplesHeight: 8000, ripplesDensity: 4, cirrus: 0.5 } },
    weather: { temperature: 15, visibility: 80000, wind: [3, 1] },
    stops: -0.7,
  },
} satisfies Record<string, Sky>;

/** Change to a sky while the game runs. */
export function show(renderer: Renderer, { sky, weather = {}, ground = {}, stops = 0, darkest = -6 }: Sky, tier: SkyTier = 'medium'): void {
  const { effects } = renderer, { time } = effects.openSky, { seconds } = effects.weather;
  effects.openSky = { ...sky, tier, time };
  effects.weather = { ...weather, seconds };
  effects.groundWater = ground;
  effects.exposure.compensation = stops;
  effects.exposure.minimum = darkest;
  renderer.skyFollowsWeather = true; // Adds the clouds that rain and snow need.
  // A real night is a million times darker than a day, and any lamp of your game would outshine it. This makes it 3000 times
  // brighter, more and more while the sun goes from 4 to 14 degrees below the horizon.
  const { openSky } = effects, [x, y, z] = openSky.sun;
  const part = min(1, max(0, (-asin(y / hypot(x, y, z)) * 180 / PI - 4) / 10)), times = 2 ** (11.5 * part * part * (3 - 2 * part));
  openSky.moonlight *= times;
  openSky.stars *= times;
  openSky.look.nightLight *= times;
}
