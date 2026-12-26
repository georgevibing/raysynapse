// Places in space: turning points by a rotation, and one place inside another.
import type { Quat, Vec3, Vector3Tuple, Vector4Tuple } from './types.js';
import { components, unit } from './math.js';

/** Where something is and how it is turned. */
export interface Pose { readonly position: Vector3Tuple; readonly rotation: Vector4Tuple }

/** @internal A point turned by a unit quaternion. */
export function turned([a, b, c, w]: Vector4Tuple, [x, y, z]: Vector3Tuple): Vector3Tuple {
  const u = 2 * (b * z - c * y), v = 2 * (c * x - a * z), t = 2 * (a * y - b * x);
  return [x + w * u + b * t - c * v, y + w * v + c * u - a * t, z + w * t + a * v - b * u];
}
/** @internal The rotation b, and then a. */
export const times = ([a, b, c, d]: Vector4Tuple, [x, y, z, w]: Vector4Tuple): Vector4Tuple => [d * x + a * w + b * z - c * y, d * y - a * z + b * w + c * x, d * z + a * y - b * x + c * w, d * w - a * x - b * y - c * z];
/** @internal The place `child`, given in the space of `parent`, in the space that the parent is in. */
export const within = (parent: Pose, child: Pose): Pose => {
  const [x, y, z] = turned(parent.rotation, child.position), [a, b, c] = parent.position;
  return { position: [a + x, b + y, c + z], rotation: times(parent.rotation, child.rotation) };
};
/** @internal Back again: `within(inverse(p), p)` is nowhere else than 0. */
export const inverse = ({ position: [x, y, z], rotation: [a, b, c, w] }: Pose): Pose => {
  const back = [-a, -b, -c, w] as const;
  return { position: turned(back, [-x, -y, -z]), rotation: back };
};
/** @internal */
export const poseOf = (place: { readonly position?: Vec3; readonly rotation?: Quat } | undefined, name: string): Pose => ({
  position: place?.position === undefined ? [0, 0, 0] : (components(place.position, 3, `${name}.position`) as unknown as Vector3Tuple),
  rotation: place?.rotation === undefined ? [0, 0, 0, 1] : unit(place.rotation, `${name}.rotation`),
});
/** @internal The rotation of a matrix, whose columns lie one after the other. */
export const rotationOf = (m: ArrayLike<number>): Vector4Tuple => {
  const axis = (i: number): number[] => { const v = [m[i]!, m[i + 1]!, m[i + 2]!], length = Math.hypot(...v) || 1; return v.map((n) => n / length); };
  const [a, b, c] = [axis(0), axis(4), axis(8)] as unknown as [Vector3Tuple, Vector3Tuple, Vector3Tuple], sum = a[0] + b[1] + c[2];
  const q = sum > 0 ? [b[2] - c[1], c[0] - a[2], a[1] - b[0], sum + 1]
    : a[0] > b[1] && a[0] > c[2] ? [1 + a[0] - b[1] - c[2], b[0] + a[1], c[0] + a[2], b[2] - c[1]]
      : b[1] > c[2] ? [b[0] + a[1], 1 + b[1] - a[0] - c[2], c[1] + b[2], c[0] - a[2]]
        : [c[0] + a[2], c[1] + b[2], 1 + c[2] - a[0] - b[1], a[1] - b[0]];
  const length = Math.hypot(...q);
  return q.map((n) => n / length) as unknown as Vector4Tuple;
};
