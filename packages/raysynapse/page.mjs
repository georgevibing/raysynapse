// SPDX-License-Identifier: MIT
// What the page tests of the package share: a small server with the finished package, a browser, and a fresh tab for each test.
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { extname, join, resolve } from 'node:path';
import { after, before, beforeEach } from 'node:test';
import { pathToFileURL } from 'node:url';

const { PLAYWRIGHT_PATH, RAYSYNAPSE_PACKAGE } = process.env;
export const skip = !PLAYWRIGHT_PATH || !RAYSYNAPSE_PACKAGE ? 'Set PLAYWRIGHT_PATH and RAYSYNAPSE_PACKAGE' : false;
export const near = (got, want, by, what = '') => assert.ok(Math.abs(got - want) <= by, `${what} ${got} is not ${want} within ${by}`);
const types = { '.js': 'text/javascript', '.wasm': 'application/wasm', '.json': 'application/json' };
// What docs/typescript.md tells a strict page to allow.
const policy = "default-src 'self'; script-src 'self' 'wasm-unsafe-eval'; style-src 'unsafe-inline'";
const refusal = `const refusal = async (call) => { try { await call(); } catch (error) { return error.code + ': ' + error.message; } return ''; };\n`;

/** Call it in a describe. `game` is the module of the page, and it finds the package below ./lib/. `files` are others, by their path. */
export function pages(browserName, game, { files = {}, args = [], timeout = 20000 } = {}) {
  let server, browser, tab;
  const logs = [];
  before(async () => {
    server = createServer((request, response) => {
      const path = new URL(request.url, 'http://x').pathname.slice(1);
      if (path === '') return response.writeHead(200, { 'content-type': 'text/html', 'content-security-policy': policy }).end('<!doctype html><title>Test</title><style>body{margin:0}canvas{width:640px;height:360px;display:block}</style><canvas></canvas><script type="module" src="game.js"></script>');
      if (path === 'game.js') return response.writeHead(200, { 'content-type': 'text/javascript' }).end(`${refusal}${game}\nObject.assign(window, { refusal, ready: true });`);
      const file = files[path] ?? join(resolve(RAYSYNAPSE_PACKAGE), 'dist', path.replace(/^lib\//, ''));
      if (!(files[path] || path.startsWith('lib/')) || !existsSync(file)) return response.writeHead(path === 'favicon.ico' ? 204 : 404).end();
      response.writeHead(200, { 'content-type': types[extname(file)] ?? 'application/octet-stream' }).end(readFileSync(file));
    });
    await new Promise((ready) => server.listen(0, '127.0.0.1', ready));
    const playwright = await import(pathToFileURL(join(PLAYWRIGHT_PATH, 'index.mjs')).href);
    browser = await playwright[browserName].launch({ headless: true, args, ...(browserName === 'chromium' && { channel: 'chromium' }) });
  });
  after(async () => { await browser?.close(); server?.close(); });
  beforeEach(async () => {
    await tab?.close();
    logs.length = 0;
    tab = await browser.newPage({ viewport: { width: 640, height: 360 } });
    tab.setDefaultTimeout(timeout);
    tab.on('console', (message) => logs.push(message.text()));
    tab.on('pageerror', (error) => logs.push('page error: ' + error.message));
    await tab.goto(`http://127.0.0.1:${server.address().port}/`);
    await tab.waitForFunction(() => window.ready).catch(() => assert.fail(logs.join('\n')));
  });
  return { logs, run: (code, value) => tab.evaluate(code, value), picture: () => tab.screenshot() };
}
