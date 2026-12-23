// The importer in a worker, so that a large model does not stop the picture. See src/importer.ts.
import { importGlb } from './gltf.js';

self.onmessage = async ({ data: { id, bytes, name, base } }) => {
  try {
    const made = await importGlb(bytes, name, base);
    self.postMessage({ id, ...made }, [made.bytes.buffer]);
  } catch (error) {
    self.postMessage({ id, error: error.message });
  }
};
self.postMessage({ ready: true });
