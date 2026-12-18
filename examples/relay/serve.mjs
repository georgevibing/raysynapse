// SPDX-License-Identifier: MIT
import { createServer } from 'node:http';
import { createReadStream, lstatSync, realpathSync } from 'node:fs';
import { join } from 'node:path';

const allowed = new Map([
  ['index.html', 'text/html; charset=utf-8'], ['relay.mjs', 'text/javascript'],
  ['relay.js', 'text/javascript'], ['relay.wasm', 'application/wasm'],
  ...['relay.data', 'relay.rig', 'spare.rig'].map(f => [f, 'application/octet-stream']),
]);

export function serveRelay(directory, intercept) {
  const root = realpathSync(directory);
  return createServer((req, res) => {
    res.setHeader('Cache-Control', 'no-store');
    res.setHeader('Cross-Origin-Resource-Policy', 'same-origin');
    res.setHeader('X-Content-Type-Options', 'nosniff');
    const name = req.url.split('?', 1)[0].slice(1) || 'index.html';
    if (intercept?.(name, res)) return;
    if (!allowed.has(name)) { res.writeHead(404).end(); return; }
    const file = join(root, name);
    const stat = lstatSync(file, { throwIfNoEntry: false });
    if (!stat?.isFile()) { res.writeHead(404).end(); return; }
    res.setHeader('Content-Type', allowed.get(name));
    res.setHeader('Content-Length', stat.size);
    createReadStream(file).on('error', () => res.destroy()).pipe(res);
  });
}

if (import.meta.main) {
  const port = Number(process.argv[3] ?? 8080);
  const server = serveRelay(process.argv[2] ?? 'out/relay-web/player');
  server.listen(port, '127.0.0.1', () => {
    console.log('Open http://127.0.0.1:' + server.address().port + '/ for Relay. Ctrl+C stops the server.');
  });
}
