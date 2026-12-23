/**
 * What went wrong, for code that handles an error.
 * - `unsupported`: this browser or device cannot draw with WebGPU
 * - `option`: a setting has a wrong name, type or value, or two settings cannot be combined
 * - `asset`: a model or picture cannot be read
 * - `budget`: the scene is full. The message names the limit in `createRenderer({ budget })`
 * - `removed`: the object, model or light was removed before this call
 * - `disposed`: the renderer was disposed before this call
 * - `device-lost`: the browser took the graphics device away. Make a new renderer
 * - `network`: a file did not download
 * - `internal`: a fault in the library. Please report it
 */
export type ErrorCode = 'unsupported' | 'option' | 'asset' | 'budget' | 'removed' | 'disposed' | 'device-lost' | 'network' | 'internal';

/** Every error this library throws on purpose. Read `code` to tell them apart. */
export class RaySynapseError extends Error {
  readonly code: ErrorCode;
  constructor(code: ErrorCode, message: string, options?: ErrorOptions) {
    super(message, options);
    this.name = 'RaySynapseError';
    this.code = code;
  }
}

export const fail = (code: ErrorCode, message: string, cause?: unknown): never => {
  throw new RaySynapseError(code, message, cause === undefined ? undefined : { cause });
};
