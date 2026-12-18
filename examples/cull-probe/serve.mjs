// SPDX-License-Identifier: MIT
// node serve.mjs PLAYER_FOLDER [PORT]
import { createServer } from 'node:http';
import { createReadStream, lstatSync, realpathSync } from 'node:fs';
import { join } from 'node:path';

const files = new Map([
  ['index.html', 'text/html; charset=utf-8'], ['probe.mjs', 'text/javascript'],
  ['cull-probe.js', 'text/javascript'], ['cull-probe.wasm', 'application/wasm'],
  ['cull-probe.data', 'application/octet-stream'],
]);

export function serveProbe(directory) {
  const root = realpathSync(directory);
  return createServer((request, response) => {
    response.setHeader('Cache-Control', 'no-store');
    response.setHeader('X-Content-Type-Options', 'nosniff');
    const name = request.url.split('?', 1)[0].slice(1) || 'index.html';
    const stat = files.has(name) ? lstatSync(join(root, name), { throwIfNoEntry: false }) : undefined;
    if (!stat?.isFile()) { response.writeHead(404).end(); return; }
    response.setHeader('Content-Type', files.get(name));
    response.setHeader('Content-Length', stat.size);
    createReadStream(join(root, name)).on('error', () => response.destroy()).pipe(response);
  });
}

if (import.meta.main) {
  const server = serveProbe(process.argv[2] ?? 'out/cull-probe-web/player');
  server.listen(Number(process.argv[3] ?? 8080), '127.0.0.1', () => {
    console.log(`Open http://127.0.0.1:${server.address().port}/ for the probe. Ctrl+C stops the server.`);
  });
}
