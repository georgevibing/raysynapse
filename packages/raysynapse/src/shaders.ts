// Which shader programs a pipeline needs, and how they get into the module.
import { fail } from './errors.js';
import type { Quality } from './options.gen.js';

/** One group from pack-shaders.mjs. */
export interface Packed { readonly format: number; readonly blocks: readonly string[]; readonly files: Readonly<Record<string, readonly number[]>> }

// Bundlers find these files because each address is written out.
export const addresses = {
  base: () => new URL('./shaders/base.json', import.meta.url),
  lobes: () => new URL('./shaders/lobes.json', import.meta.url),
  scatter: () => new URL('./shaders/scatter.json', import.meta.url),
  reflections: () => new URL('./shaders/reflections.json', import.meta.url),
  fog: () => new URL('./shaders/fog.json', import.meta.url),
  occlusion: () => new URL('./shaders/occlusion.json', import.meta.url),
  probes: () => new URL('./shaders/probes.json', import.meta.url),
  indirect: () => new URL('./shaders/indirect.json', import.meta.url),
  filters: () => new URL('./shaders/filters.json', import.meta.url),
  refinement: () => new URL('./shaders/refinement.json', import.meta.url),
  cutouts: () => new URL('./shaders/cutouts.json', import.meta.url),
  motion: () => new URL('./shaders/motion.json', import.meta.url),
  joint: () => new URL('./shaders/joint.json', import.meta.url),
  'grid-base': () => new URL('./shaders/grid-base.json', import.meta.url),
  'grid-lobes': () => new URL('./shaders/grid-lobes.json', import.meta.url),
  'grid-scatter': () => new URL('./shaders/grid-scatter.json', import.meta.url),
  'grid-occlusion': () => new URL('./shaders/grid-occlusion.json', import.meta.url),
  'grid-filters': () => new URL('./shaders/grid-filters.json', import.meta.url),
  'grid-refinement': () => new URL('./shaders/grid-refinement.json', import.meta.url),
  'grid-cutouts': () => new URL('./shaders/grid-cutouts.json', import.meta.url),
  'grid-motion': () => new URL('./shaders/grid-motion.json', import.meta.url),
  'grid-joint': () => new URL('./shaders/grid-joint.json', import.meta.url),
};
export type Group = keyof typeof addresses;

/** The groups that a pipeline with these settings draws with. base is always first. */
export function groupsFor(quality: Quality): Group[] {
  const groups: Group[] = ['base'];
  const cameras: [boolean, Group][] = [
    [quality.lobes, 'lobes'], [quality.scatterBlur, 'scatter'], [quality.ambientOcclusion, 'occlusion'], [quality.pageFilter !== 'soft', 'filters'],
    [quality.directionalRefinement, 'refinement'], [quality.sampleCutouts, 'cutouts'], [quality.differentialMotion, 'motion'], [quality.jointFiltering, 'joint'],
  ];
  for (const [on, group] of cameras) if (on) groups.push(group);
  if (quality.screenReflections) groups.push('reflections');
  if (quality.fogTile > 0) groups.push('fog');
  if (quality.indirectSurfaces) groups.push('indirect');
  if (quality.diffuseGrid) {
    groups.push('probes', 'grid-base');
    for (const [on, group] of cameras) if (on) groups.push(`grid-${group}` as Group);
  }
  return groups;
}

export const unpack = (group: Packed, base: Packed): [name: string, text: string][] =>
  Object.entries(group.files).map(([name, row]) => [name, row.map((i) => (i < 0 ? base.blocks[-1 - i] : group.blocks[i]) ?? fail('internal', `The shader ${name} is incomplete`)).join('')]);
