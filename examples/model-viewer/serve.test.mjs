import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { once } from 'node:events';
import { mkdirSync, mkdtempSync, readdirSync, realpathSync, rmSync, symlinkSync, writeFileSync } from 'node:fs';
import { request as httpRequest } from 'node:http';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { ALLOWED_FILES, createViewerServer, DEFAULT_PORT, HOST, parsePort } from './serve.mjs';

const serveScript = resolve(import.meta.dirname, 'serve.mjs');
const WASM_MAGIC = Buffer.from([0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00]);

function createFixture(t, { optional = true } = {}) {
  const base = realpathSync(tmpdir());
  const workspace = mkdtempSync(join(base, 'rs-viewer-serve-'));
  const playerDir = join(workspace, 'player');
  mkdirSync(playerDir, { recursive: true });
  t.after(() => rmSync(workspace, { recursive: true, force: true }));

  const files = {
    'index.html': Buffer.from('<!doctype html><title>Viewer</title><canvas></canvas>\n'),
    'viewer.js': Buffer.from('export default async function createViewer() { return {}; }\n'),
    'viewer.wasm': WASM_MAGIC,
    'pack-glb.mjs': Buffer.from('export async function packGlb() { return {}; }\n'),
    'glb-camera.mjs': Buffer.from('export const extractCamera = () => null;\n'),
    'viewer-ui.mjs': Buffer.from('export const ui = true;\n'),
    'styles.css': Buffer.from('canvas { display: block; }\n'),
    'studio.mjs': Buffer.from('export const studio = true;\n'),
    'quality.mjs': Buffer.from('export const quality = true;\n'),
    'import-report.mjs': Buffer.from('export const describe = true;\n'),
    'camera.mjs': Buffer.from('export const camera = true;\n'),
  };
  if (optional) {
    files['viewer.data'] = Buffer.from([0x53, 0x43, 0x45, 0x4e, 0x45, 0x30, 0x30, 0x31]);
    files['favicon.svg'] = Buffer.from('<svg xmlns="http://www.w3.org/2000/svg"></svg>\n');
  }

  for (const [name, content] of Object.entries(files)) {
    writeFileSync(join(playerDir, name), content);
  }
  return { workspace, playerDir, files };
}

function rawRequest({ port, path, method = 'GET', host = `${HOST}:${port}`, body }) {
  return new Promise((resolvePromise, reject) => {
    const payload =
      body === undefined ? undefined : Buffer.isBuffer(body) ? body : Buffer.from(body, 'utf8');
    const headers = { Host: host };
    if (payload !== undefined) {
      headers['Content-Length'] = payload.length;
    }
    const req = httpRequest(
      {
        hostname: HOST,
        port,
        path,
        method,
        agent: false,
        setHost: false,
        headers,
      },
      (res) => {
        const chunks = [];
        res.on('error', reject);
        res.on('data', (chunk) => chunks.push(chunk));
        res.on('end', () => {
          resolvePromise({
            status: res.statusCode,
            headers: res.headers,
            body: Buffer.concat(chunks),
          });
        });
      },
    );
    req.on('error', reject);
    if (payload !== undefined) {
      req.end(payload);
    } else {
      req.end();
    }
  });
}

test('parsePort accepts defaults, 0 and valid TCP ports while rejecting invalid values', () => {
  assert.equal(parsePort(undefined), DEFAULT_PORT);
  assert.equal(parsePort(0), 0);
  assert.equal(parsePort('0'), 0);
  assert.equal(parsePort('8080'), 8080);
  assert.equal(parsePort(65535), 65535);

  for (const bad of [-1, 65536, 1.5, Number.NaN, '', 'abc', '8080.5', '-80', '70000', null]) {
    assert.throws(() => parsePort(bad), RangeError);
  }
});

test('allowlists every file the web build stages into the player folder', () => {
  // CMakeLists.txt copies all of web/, the shared model report and the Basis transcoder.
  const staged = [...readdirSync(resolve(import.meta.dirname, 'web')), 'model-report.mjs',
    'basis_transcoder.js', 'basis_transcoder.wasm', 'viewer.js', 'viewer.wasm', 'viewer.data'];
  for (const name of staged) assert.ok(Object.hasOwn(ALLOWED_FILES, name), `serve.mjs does not serve ${name}`);
});

test('serves allowlisted player files on 127.0.0.1 with MIME types and headers', async (t) => {
  const { playerDir, files } = createFixture(t);
  const server = await createViewerServer(playerDir, { port: 0 });
  t.after(() => server.close());

  assert.equal(server.host, '127.0.0.1');
  assert.ok(server.port > 0);
  assert.equal(server.url, `http://127.0.0.1:${server.port}/`);

  for (const [name, expectedBody] of Object.entries(files)) {
    const res = await rawRequest({ port: server.port, path: `/${name}` });
    assert.equal(res.status, 200, `GET /${name}`);
    assert.equal(res.headers['content-type'], ALLOWED_FILES[name]);
    assert.equal(Number(res.headers['content-length']), expectedBody.length);
    assert.equal(res.headers['cache-control'], 'no-store');
    assert.equal(res.headers['x-content-type-options'], 'nosniff');
    assert.equal(res.headers['cross-origin-resource-policy'], 'same-origin');
    assert.deepEqual(res.body, expectedBody);
  }

  for (const rootPath of ['/', '/?quality=high']) {
    const res = await rawRequest({ port: server.port, path: rootPath });
    assert.equal(res.status, 200);
    assert.equal(res.headers['content-type'], 'text/html; charset=utf-8');
    assert.deepEqual(res.body, files['index.html']);
  }

  const head = await rawRequest({ port: server.port, path: '/viewer.wasm', method: 'HEAD' });
  assert.equal(head.status, 200);
  assert.equal(head.headers['content-type'], 'application/wasm');
  assert.equal(Number(head.headers['content-length']), WASM_MAGIC.length);
  assert.equal(head.body.length, 0);

  const ico = await rawRequest({ port: server.port, path: '/favicon.ico' });
  assert.equal(ico.status, 204);
  assert.equal(ico.body.length, 0);
});

test('starts without optional viewer.data or favicon.svg and returns 404 when absent', async (t) => {
  const { playerDir } = createFixture(t, { optional: false });
  const server = await createViewerServer(playerDir, { port: 0 });
  t.after(() => server.close());

  assert.equal((await rawRequest({ port: server.port, path: '/' })).status, 200);
  assert.equal((await rawRequest({ port: server.port, path: '/viewer.data' })).status, 404);
  assert.equal((await rawRequest({ port: server.port, path: '/favicon.svg' })).status, 404);
});

test('blocks unlisted files, uploads, non-GET/HEAD methods and foreign Host headers', async (t) => {
  const { playerDir } = createFixture(t);
  writeFileSync(join(playerDir, 'secret.txt'), 'private');
  writeFileSync(join(playerDir, 'example.pack'), 'pack');
  writeFileSync(join(playerDir, 'viewer.js.map'), 'map');
  mkdirSync(join(playerDir, 'nested'));
  writeFileSync(join(playerDir, 'nested', 'index.html'), 'nested');

  const server = await createViewerServer(playerDir, { port: 0 });
  t.after(() => server.close());

  for (const blocked of ['/secret.txt', '/example.pack', '/viewer.js.map', '/nested/index.html']) {
    const res = await rawRequest({ port: server.port, path: blocked });
    assert.equal(res.status, 404, `Expected 404 for ${blocked}`);
    assert.doesNotMatch(res.body.toString('utf8'), /private|pack|map|nested/);
  }

  for (const method of ['POST', 'PUT', 'DELETE', 'PATCH', 'OPTIONS']) {
    const res = await rawRequest({
      port: server.port,
      path: '/viewer.js',
      method,
      body: 'upload-attempt',
    });
    assert.equal(res.status, 405, `Expected 405 for ${method}`);
    assert.equal(res.headers.allow, 'GET, HEAD');
  }

  const wrongPort = server.port === 65535 ? 65534 : server.port + 1;
  for (const badHost of [`localhost:${server.port}`, 'evil.example:8080', `${HOST}:${wrongPort}`]) {
    const res = await rawRequest({ port: server.port, path: '/', host: badHost });
    assert.equal(res.status, 403, `Expected 403 for Host "${badHost}"`);
  }

  const emptyHost = await rawRequest({ port: server.port, path: '/', host: '' });
  assert.ok(
    emptyHost.status === 400 || emptyHost.status === 403,
    `Expected 400 or 403 for empty Host, got ${emptyHost.status}`,
  );

  const healthy = await rawRequest({ port: server.port, path: '/' });
  assert.equal(healthy.status, 200);
});

test('blocks path traversal, encoded traversal, null bytes and dotfiles', async (t) => {
  const { workspace, playerDir } = createFixture(t);
  writeFileSync(join(workspace, 'outside.txt'), 'secret-outside');
  writeFileSync(join(playerDir, '.env'), 'SECRET=1');
  writeFileSync(join(playerDir, '.hidden'), 'hidden');
  mkdirSync(join(playerDir, '.git'));
  writeFileSync(join(playerDir, '.git', 'HEAD'), 'ref: refs/heads/main');

  const server = await createViewerServer(playerDir, { port: 0 });
  t.after(() => server.close());

  for (const traversal of [
    '/../outside.txt',
    '/%2e%2e/outside.txt',
    '/..%2foutside.txt',
    '/..\\outside.txt',
    '/%2e%2e%5coutside.txt',
    '//index.html',
    '/index.html%00.js',
    '/%c0%afindex.html',
  ]) {
    const res = await rawRequest({ port: server.port, path: traversal });
    assert.equal(res.status, 400, `Expected 400 for ${traversal}`);
    assert.doesNotMatch(res.body.toString('utf8'), /secret-outside/);
  }

  for (const dotPath of ['/.env', '/.hidden', '/%2eenv', '/.git/HEAD']) {
    const res = await rawRequest({ port: server.port, path: dotPath });
    assert.equal(res.status, 403, `Expected 403 for ${dotPath}`);
    assert.doesNotMatch(res.body.toString('utf8'), /SECRET|hidden|refs/);
  }
});

test('refuses symlinked player roots and symlinked or non-regular files', async (t) => {
  const { workspace, playerDir } = createFixture(t);
  const linkedRoot = join(workspace, 'linked-player');
  symlinkSync(playerDir, linkedRoot, process.platform === 'win32' ? 'junction' : 'dir');

  await assert.rejects(createViewerServer(linkedRoot, { port: 0 }), /symlinked player directory/i);

  const outsideDir = join(workspace, 'outside-dir');
  mkdirSync(outsideDir);
  const linkedEntry = join(playerDir, 'viewer.data');
  rmSync(linkedEntry);
  symlinkSync(outsideDir, linkedEntry, process.platform === 'win32' ? 'junction' : 'dir');

  const outsideFile = join(workspace, 'secret-target.css');
  writeFileSync(outsideFile, 'body { color: red; }');
  let fileSymlinkCreated = false;
  const linkedCss = join(playerDir, 'styles.css');
  try {
    rmSync(linkedCss);
    symlinkSync(outsideFile, linkedCss, 'file');
    fileSymlinkCreated = true;
  } catch (error) {
    if (error.code !== 'EPERM') throw error;
    writeFileSync(linkedCss, 'canvas { display: block; }\n');
  }

  const server = await createViewerServer(playerDir, { port: 0 });
  t.after(() => server.close());

  const dirLinkRes = await rawRequest({ port: server.port, path: '/viewer.data' });
  assert.equal(dirLinkRes.status, 403);

  if (fileSymlinkCreated) {
    const fileLinkRes = await rawRequest({ port: server.port, path: '/styles.css' });
    assert.equal(fileLinkRes.status, 403);
    assert.doesNotMatch(fileLinkRes.body.toString('utf8'), /color: red/);
  }
});

test('validates startup directory, busy ports and idempotent close', async (t) => {
  const { workspace, playerDir } = createFixture(t);

  await assert.rejects(
    createViewerServer(join(workspace, 'missing'), { port: 0 }),
    /does not exist/i,
  );

  const emptyDir = join(workspace, 'empty');
  mkdirSync(emptyDir);
  await assert.rejects(createViewerServer(emptyDir, { port: 0 }), /missing index\.html/i);

  const plainFile = join(workspace, 'not-a-dir.txt');
  writeFileSync(plainFile, 'hello');
  await assert.rejects(createViewerServer(plainFile, { port: 0 }), /not a directory/i);

  const first = await createViewerServer(playerDir, { port: 0 });
  t.after(() => first.close());
  await assert.rejects(createViewerServer(playerDir, { port: first.port }), /already in use/i);

  const url = first.url;
  await first.close();
  await first.close();
  await assert.rejects(fetch(url));
});

test('CLI prints help, reports bad arguments and serves cleanly until stopped', async (t) => {
  const help = spawnSync(process.execPath, [serveScript, '--help'], { encoding: 'utf8' });
  assert.equal(help.status, 0, help.stderr);
  assert.match(help.stdout, /Usage: node examples\/model-viewer\/serve\.mjs/);

  const missing = spawnSync(process.execPath, [serveScript], { encoding: 'utf8' });
  assert.equal(missing.status, 1);
  assert.match(missing.stderr, /Expected <player-dir>/);

  const { playerDir } = createFixture(t);
  const badPort = spawnSync(process.execPath, [serveScript, playerDir, '99999'], {
    encoding: 'utf8',
  });
  assert.equal(badPort.status, 1);
  assert.match(badPort.stderr, /Invalid port/);

  const child = spawn(process.execPath, [serveScript, playerDir, '0'], {
    stdio: ['ignore', 'pipe', 'pipe'],
  });
  let stdout = '';
  let stderr = '';
  child.stderr.on('data', (chunk) => {
    stderr += chunk.toString('utf8');
  });

  try {
    const url = await new Promise((resolveUrl, rejectUrl) => {
      const onEarlyExit = (code) => {
        clearTimeout(timer);
        rejectUrl(new Error(`Server exited early with code ${code}. stderr: ${stderr}`));
      };
      const timer = setTimeout(() => {
        child.off('exit', onEarlyExit);
        rejectUrl(new Error(`Server did not print URL. stderr: ${stderr}`));
      }, 10000);
      child.once('exit', onEarlyExit);
      child.stdout.on('data', (chunk) => {
        stdout += chunk.toString('utf8');
        const match = stdout.match(/http:\/\/127\.0\.0\.1:\d+\//);
        if (match) {
          clearTimeout(timer);
          child.off('exit', onEarlyExit);
          resolveUrl(match[0]);
        }
      });
    });

    const home = await fetch(url);
    assert.equal(home.status, 200);
    const wasm = await fetch(`${url}viewer.wasm`);
    assert.equal(wasm.status, 200);
    assert.equal(wasm.headers.get('content-type'), 'application/wasm');

    const exited = once(child, 'close');
    child.kill('SIGTERM');
    const [code, signal] = await exited;
    if (process.platform === 'win32') {
      assert.ok(code === 0 || signal === 'SIGTERM', `Unexpected exit: ${code} / ${signal}`);
    } else {
      assert.equal(code, 0, `Expected graceful exit 0, got ${code} / ${signal}`);
    }
    await assert.rejects(fetch(url));
  } finally {
    if (child.exitCode === null && child.signalCode === null) {
      child.kill('SIGKILL');
    }
  }
});
