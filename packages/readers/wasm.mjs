// SPDX-License-Identifier: MIT
// Where the compiled readers are. The npm package replaces this file with one that downloads them.
import { readFileSync } from 'node:fs';
import { join } from 'node:path';

export const wasm = async (name) => readFileSync(join(import.meta.dirname, name));
