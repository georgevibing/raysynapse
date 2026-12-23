// @gltf-transform/core with a NodeIO that reads the files in memory.
import { WebIO } from '@gltf-transform/core';
import { readFileSync, writeFileSync } from './node.js';

export * from '@gltf-transform/core';
export class NodeIO extends WebIO {
  async readAsJSON(path) { return this.binaryToJSON(readFileSync(path)); }
  async read(path) { return this.readJSON(await this.readAsJSON(path)); }
  async write(path, doc) { writeFileSync(path, await this.writeBinary(doc)); }
}
