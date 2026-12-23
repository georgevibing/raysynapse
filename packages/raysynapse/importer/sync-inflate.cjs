// pngjs/lib/sync-inflate.js reaches into the zlib of Node. This gives the same bytes.
const { inflateSync } = require('./node.js');
module.exports = (bytes, { maxLength } = {}) => {
  const out = inflateSync(bytes);
  return maxLength && out.length > maxLength ? out.subarray(0, maxLength) : out;
};
