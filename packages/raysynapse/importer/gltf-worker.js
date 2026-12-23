// The importer in a worker, so that a large model does not stop the picture. See src/importer.ts.
import { importFile } from './gltf.js';

self.onmessage = async ({ data: { id, bytes, name, from } }) => {
  try {
    const made = await importFile(bytes, name, from);
    self.postMessage({ id, ...made }, [made.bytes.buffer]);
  } catch (error) {
    self.postMessage({ id, error: error.message });
  }
};
self.postMessage({ ready: true });
