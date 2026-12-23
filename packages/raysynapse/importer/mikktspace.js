// mikktspace is built for Node or for one kind of bundler. Start its module by hand.
import * as glue from 'mikktspace/dist/module/mikktspace_module_bg.js';
import bytes from 'mikktspace/dist/module/mikktspace_module_bg.wasm';
import { set } from './mikktspace-wasm.js';

export const ready = WebAssembly.instantiate(bytes, { './mikktspace_module_bg.js': glue }).then(({ instance }) => set(instance.exports));
export const { generateTangents } = glue;
