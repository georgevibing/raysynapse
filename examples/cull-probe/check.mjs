// SPDX-License-Identifier: MIT
// node check.mjs PLAYER_FOLDER CAPTURE_FOLDER
// Runs the page in hardware Chromium with and without indirect-first-instance.
// Exit code 1 means a failed view. Code 3 means the views match, but the intended path did not run.
// Set CULL_PLAYWRIGHT to the installed Playwright module when it is not local.
import { createRequire } from 'node:module';
import { mkdirSync } from 'node:fs';
import { join, resolve } from 'node:path';
import assert from 'node:assert/strict';
import { serveProbe } from './serve.mjs';

const require = createRequire(import.meta.url);
const { chromium } = require(process.env.CULL_PLAYWRIGHT || 'playwright');
const [player, folder] = process.argv.slice(2);
assert(player && folder, 'node check.mjs PLAYER_FOLDER CAPTURE_FOLDER');
const captures = resolve(folder);
mkdirSync(captures, { recursive: true });

const server = serveProbe(resolve(player));
await new Promise((ready) => server.listen(0, '127.0.0.1', ready));
const origin = `http://127.0.0.1:${server.address().port}`;
let browser, failed = false, missed = false;
try {
  browser = await chromium.launch({ channel: 'chromium', headless: true, args: ['--force-high-performance-gpu'] });
  const page = await browser.newPage({ viewport: { width: 1400, height: 1000 }, deviceScaleFactor: 1 });
  page.on('console', (item) => { if (item.type() === 'error') console.error(item.text()); });
  for (const query of ['', '?fallback']) {
    await page.goto(`${origin}/${query}`);
    const result = await page.evaluate(() => window.ready.then((r) => r, (e) => ({ ok: false, stopped: String(e) })));
    const request = query ? 'host' : 'gpu', used = result.routes?.join('+') || 'none';
    await page.screenshot({ path: join(captures, `requested-${request}-used-${used}.png`), fullPage: true });
    const verdict = !result.ok ? 'FAILED ' + JSON.stringify(result)
      : result.covered ? 'All views match' : 'Views match, but the requested path was NOT TESTED';
    console.log(`Requested ${request}, used ${used}. ${verdict}`);
    failed ||= !result.ok;
    missed ||= result.ok && !result.covered;
  }
} finally {
  await browser?.close();
  server.close();
}
process.exitCode = failed ? 1 : missed ? 3 : 0;
