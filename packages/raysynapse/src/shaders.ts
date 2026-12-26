// Which shader programs a pipeline needs, and how they get into the module.
import { fail } from './errors.js';
import type { Quality } from './options.gen.js';

/** One group from pack-shaders.mjs, which explains the parts. */
export interface Packed {
  readonly format: number;
  readonly files: readonly string[];
  readonly sets: readonly (readonly number[])[];
  readonly of: readonly number[];
  readonly shared: readonly (readonly [set: number, from: number, count: number])[];
  readonly text: string;
  /** Only in base: which build of the package this is. */
  readonly id?: string;
}

// Bundlers find these files because each address is written out.
export const addresses = {
  base: () => new URL('./shaders/base.json', import.meta.url),
  sky: () => new URL('./shaders/sky.json', import.meta.url),
  plain: () => new URL('./shaders/plain.json', import.meta.url),
  direct: () => new URL('./shaders/direct.json', import.meta.url),
  samples: () => new URL('./shaders/samples.json', import.meta.url),
  rest: () => new URL('./shaders/rest.json', import.meta.url),
  lobes: () => new URL('./shaders/lobes.json', import.meta.url),
  scatter: () => new URL('./shaders/scatter.json', import.meta.url),
  reflections: () => new URL('./shaders/reflections.json', import.meta.url),
  fog: () => new URL('./shaders/fog.json', import.meta.url),
  outlines: () => new URL('./shaders/outlines.json', import.meta.url),
  debug: () => new URL('./shaders/debug.json', import.meta.url),
  fire: () => new URL('./shaders/fire.json', import.meta.url),
  ground: () => new URL('./shaders/ground.json', import.meta.url),
  behind: () => new URL('./shaders/behind.json', import.meta.url),
  hidden: () => new URL('./shaders/hidden.json', import.meta.url),
  clusters: () => new URL('./shaders/clusters.json', import.meta.url),
  occlusion: () => new URL('./shaders/occlusion.json', import.meta.url),
  contact: () => new URL('./shaders/contact.json', import.meta.url),
  probes: () => new URL('./shaders/probes.json', import.meta.url),
  indirect: () => new URL('./shaders/indirect.json', import.meta.url),
  filters: () => new URL('./shaders/filters.json', import.meta.url),
  refinement: () => new URL('./shaders/refinement.json', import.meta.url),
  cutouts: () => new URL('./shaders/cutouts.json', import.meta.url),
  'open-sky': () => new URL('./shaders/open-sky.json', import.meta.url),
  weather: () => new URL('./shaders/weather.json', import.meta.url),
  motion: () => new URL('./shaders/motion.json', import.meta.url),
  joint: () => new URL('./shaders/joint.json', import.meta.url),
  'grid-base': () => new URL('./shaders/grid-base.json', import.meta.url),
  'grid-lobes': () => new URL('./shaders/grid-lobes.json', import.meta.url),
  'grid-scatter': () => new URL('./shaders/grid-scatter.json', import.meta.url),
  'grid-ground': () => new URL('./shaders/grid-ground.json', import.meta.url),
  'grid-occlusion': () => new URL('./shaders/grid-occlusion.json', import.meta.url),
  'grid-filters': () => new URL('./shaders/grid-filters.json', import.meta.url),
  'grid-refinement': () => new URL('./shaders/grid-refinement.json', import.meta.url),
  'grid-cutouts': () => new URL('./shaders/grid-cutouts.json', import.meta.url),
  'grid-motion': () => new URL('./shaders/grid-motion.json', import.meta.url),
  'grid-joint': () => new URL('./shaders/grid-joint.json', import.meta.url),
};
export type Group = keyof typeof addresses;

/** What groupsFor may leave out by mistake. The engine names a program that it misses, and then these load. */
export const spare: readonly Group[] = ['sky', 'plain', 'direct', 'samples', 'rest'];

/** The groups that a pipeline with these settings draws with. base is always first. `sky` tells whether a picture is behind the scene, `ground` whether terrain has layers, and `behind` whether a surface shader of the game reads what is behind it. */
export function groupsFor(quality: Partial<Quality>, sky: boolean, ground = false, behind = false): Group[] {
  const groups: Group[] = ['base'];
  if (sky) groups.push('sky');
  if (!quality.shadowPages) groups.push('plain');
  if (quality.sceneSamples === 4) groups.push('samples');
  else if (quality.temporalScale === undefined || quality.temporalScale === 'off') groups.push('direct');
  const cameras: [boolean | undefined, Group][] = [
    [quality.lobes, 'lobes'], [quality.scatterBlur, 'scatter'], [quality.ambientOcclusion, 'occlusion'], [(quality.pageFilter ?? 'soft') !== 'soft', 'filters'],
    [quality.directionalRefinement, 'refinement'], [quality.sampleCutouts, 'cutouts'], [quality.differentialMotion, 'motion'], [quality.jointFiltering, 'joint'], [ground, 'ground'],
  ];
  for (const [on, group] of cameras) if (on) groups.push(group);
  if (quality.contactShadows) groups.push('contact');
  if (quality.screenReflections) groups.push('reflections');
  if (quality.fogTile) groups.push('fog');
  if (quality.openSky) groups.push('open-sky');
  if (quality.weather) groups.push('weather');
  if (quality.outlineSamples) groups.push('outlines');
  if (quality.debugDraw) groups.push('debug');
  if (quality.volumes) groups.push('fire');
  if (behind) groups.push('behind');
  // Both are on unless a game turns them off, and read the same depth.
  if (quality.shadowPages && (quality.occlusionCulling !== false || quality.virtualGeometry !== 0)) groups.push('hidden');
  if (quality.shadowPages && quality.virtualGeometry !== 0) groups.push('clusters');
  if (quality.indirectSurfaces) groups.push('indirect');
  if (quality.diffuseGrid) {
    groups.push('probes', 'grid-base');
    for (const [on, group] of cameras) if (on) groups.push(`grid-${group}` as Group);
  }
  return groups;
}

export function unpack(group: Packed, base: Packed): [name: string, text: string][] {
  const lines = group.text.split('\n'), shared = base.text.split('\n'), texts: string[][] = group.files.map(() => []);
  const give = (set: number, some: readonly string[]): void => { for (const file of group.sets[set]!) texts[file]!.push(...some); };
  // A cache can hold a file of another version.
  if (group.format !== 2 || base.format !== 2 || group.shared.some(([, from, count]) => from + count > shared.length)) fail('internal', 'The shader files are from different versions of raysynapse. Install the package again and clear the bundler cache');
  group.of.forEach((set, i) => give(set, [lines[i]!]));
  for (const [set, from, count] of group.shared) give(set, shared.slice(from, from + count));
  return group.files.map((name, i) => [name, texts[i]!.join('\n')]);
}
