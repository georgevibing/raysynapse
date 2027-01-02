// Replaces pngjs/lib/sync-inflate.js, which depends on internals of zlib in Node. The output is the same.
const { inflateSync } = require('./node.js');
module.exports = (bytes, { maxLength } = {}) => {
  const out = inflateSync(bytes);
  return maxLength && out.length > maxLength ? out.subarray(0, maxLength) : out;
};
