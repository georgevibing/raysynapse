// Values that the whole API takes and gives.

export type Vector2Tuple = readonly [x: number, y: number];
export type Vector3Tuple = readonly [x: number, y: number, z: number];
export type Vector4Tuple = readonly [x: number, y: number, z: number, w: number];

/** Two numbers, or an object with x and y. */
export type Vec2 = Vector2Tuple | { readonly x: number; readonly y: number };
/** Three numbers, or an object with x, y and z, such as a position of this library or of another one. */
export type Vec3 = Vector3Tuple | { readonly x: number; readonly y: number; readonly z: number };
/** Four numbers, or an object with x, y, z and w. */
export type Vec4 = Vector4Tuple | { readonly x: number; readonly y: number; readonly z: number; readonly w: number };
/** A rotation as a unit quaternion. */
export type Quat = Vec4;

/** Some fields of an options struct. A field that is left out keeps its default. */
export type Input<T> = {
  -readonly [K in keyof T]?: T[K] extends Vector2Tuple ? Vec2
    : T[K] extends Vector3Tuple ? Vec3
    : T[K] extends Vector4Tuple ? Vec4
    : T[K] extends Vector3Tuple | null ? Vec3 | null
    : T[K] extends readonly (infer Item)[] ? readonly Input<Item>[]
    : T[K] extends object ? Input<T[K]>
    : T[K];
};

/** A quality level, from the fastest to the best looking. */
export type Level = 'low' | 'medium' | 'high';
/** Two corners of a box. */
export interface Box { readonly min: Vector3Tuple; readonly max: Vector3Tuple }
/** `GPUDevice`, where TypeScript knows it: from version 6, or with `@webgpu/types`. */
export type Device = typeof globalThis extends { GPUDevice: { prototype: infer Known } } ? Known : unknown;
