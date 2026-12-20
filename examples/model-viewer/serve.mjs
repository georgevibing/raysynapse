import { once } from 'node:events';
import { createReadStream } from 'node:fs';
import { lstat, realpath } from 'node:fs/promises';
import { createServer } from 'node:http';
import { join, resolve } from 'node:path';
import { pipeline } from 'node:stream/promises';

export const HOST = '127.0.0.1';
export const DEFAULT_PORT = 8080;

export const ALLOWED_FILES = Object.freeze({
  'index.html': 'text/html; charset=utf-8',
  'viewer.js': 'text/javascript; charset=utf-8',
  'viewer.wasm': 'application/wasm',
  'viewer.data': 'application/octet-stream',
  'demo.pack': 'application/octet-stream',
  'demo.rig': 'application/octet-stream',
  'demo.stage': 'text/plain; charset=utf-8',
  'studio.mjs': 'text/javascript; charset=utf-8',
  'quality.mjs': 'text/javascript; charset=utf-8',
  'import-report.mjs': 'text/javascript; charset=utf-8',
  'model-report.mjs': 'text/javascript; charset=utf-8',
  'glb-camera.mjs': 'text/javascript; charset=utf-8',
  'lobes.mjs': 'text/javascript; charset=utf-8',
  'tool-revision.mjs': 'text/javascript; charset=utf-8',
  'basis_transcoder.js': 'text/javascript; charset=utf-8',
  'basis_transcoder.wasm': 'application/wasm',
  'pack-glb.mjs': 'text/javascript; charset=utf-8',
  'viewer-ui.mjs': 'text/javascript; charset=utf-8',
  'styles.css': 'text/css; charset=utf-8',
  'camera.mjs': 'text/javascript; charset=utf-8',
  'favicon.svg': 'image/svg+xml',
});

const SECURITY_HEADERS = Object.freeze({
  'Cache-Control': 'no-store',
  'Cross-Origin-Resource-Policy': 'same-origin',
  'Referrer-Policy': 'no-referrer',
  'X-Content-Type-Options': 'nosniff',
});

const USAGE = `Usage: node examples/model-viewer/serve.mjs <player-dir> [port]

Serves a built RaySynapse model-viewer web player on http://${HOST}:<port>/
  player-dir  Built player folder containing index.html (e.g. out/viewer-web/player)
  port        Optional TCP port 0-65535 (default ${DEFAULT_PORT}; use 0 for automatic)
  --help      Show this message`;

export function parsePort(value) {
  if (value === undefined) return DEFAULT_PORT;
  if (typeof value === 'number') {
    if (Number.isInteger(value) && value >= 0 && value <= 65535) return value;
    throw new RangeError(`Invalid port "${value}". Expected an integer from 0 to 65535.`);
  }
  if (typeof value === 'string' && /^\d+$/.test(value)) {
    const parsed = Number(value);
    if (Number.isSafeInteger(parsed) && parsed >= 0 && parsed <= 65535) return parsed;
  }
  throw new RangeError(`Invalid port "${value}". Expected an integer from 0 to 65535.`);
}

function drainBounded(req, maxBytes = 65536, timeoutMs = 200) {
  const hasBody =
    ('content-length' in req.headers && req.headers['content-length'] !== '0') ||
    'transfer-encoding' in req.headers;
  if (req.readableEnded || req.complete || !hasBody) {
    req.resume();
    return Promise.resolve(true);
  }
  return new Promise((resolveDrain) => {
    let seen = 0;
    let done = false;
    const finish = (drained) => {
      if (done) return;
      done = true;
      clearTimeout(timer);
      req.off('data', onData);
      req.off('end', onEnd);
      req.off('error', onAbort);
      req.off('aborted', onAbort);
      resolveDrain(drained);
    };
    const onData = (chunk) => {
      seen += chunk.length;
      if (seen > maxBytes) {
        req.pause();
        finish(false);
      }
    };
    const onEnd = () => finish(true);
    const onAbort = () => finish(false);
    const timer = setTimeout(() => {
      req.pause();
      finish(false);
    }, timeoutMs);
    req.on('data', onData);
    req.once('end', onEnd);
    req.once('error', onAbort);
    req.once('aborted', onAbort);
    req.resume();
  });
}

function sendText(req, res, status, message, extraHeaders = {}) {
  if (res.destroyed || res.writableEnded) return;
  const body = Buffer.from(message, 'utf8');
  res.writeHead(status, {
    ...SECURITY_HEADERS,
    'Content-Type': 'text/plain; charset=utf-8',
    'Content-Length': body.length,
    ...extraHeaders,
  });
  res.end(req.method === 'HEAD' ? undefined : body);
}

function parseRequestPath(rawUrl) {
  if (typeof rawUrl !== 'string' || !rawUrl.startsWith('/')) {
    return { status: 400, message: 'Bad Request\n' };
  }
  const queryIndex = rawUrl.indexOf('?');
  const rawPath = queryIndex === -1 ? rawUrl : rawUrl.slice(0, queryIndex);
  if (rawPath.includes('\0') || rawPath.includes('\\') || rawPath.includes('//')) {
    return { status: 400, message: 'Bad Request\n' };
  }
  let decoded;
  try {
    decoded = decodeURIComponent(rawPath);
  } catch {
    return { status: 400, message: 'Bad Request\n' };
  }
  if (decoded.includes('\0') || decoded.includes('\\') || decoded.includes('//')) {
    return { status: 400, message: 'Bad Request\n' };
  }
  const segments = decoded === '/' ? [] : decoded.slice(1).split('/');
  if (segments.some((segment) => segment === '.' || segment === '..')) {
    return { status: 400, message: 'Bad Request\n' };
  }
  if (segments.some((segment) => segment.startsWith('.'))) {
    return { status: 403, message: 'Forbidden\n' };
  }
  if (rawPath !== decoded) {
    return { status: 404, message: 'Not Found\n' };
  }
  const name = rawPath === '/' ? 'index.html' : rawPath.slice(1);
  if (name === 'favicon.ico') {
    return { status: 204 };
  }
  if (!Object.hasOwn(ALLOWED_FILES, name)) {
    return { status: 404, message: 'Not Found\n' };
  }
  return { status: 200, name, contentType: ALLOWED_FILES[name] };
}

async function resolvePublicFile(root, name) {
  const file = join(root, name);
  const info = await lstat(file);
  if (info.isSymbolicLink() || !info.isFile()) {
    const error = new Error(`Refusing non-regular or linked file: ${name}`);
    error.statusCode = 403;
    throw error;
  }
  const real = await realpath(file);
  if (real !== file) {
    const error = new Error(`Resolved path escaped player root: ${name}`);
    error.statusCode = 403;
    throw error;
  }
  return { file, size: info.size };
}

async function resolvePlayerRoot(directory) {
  if (typeof directory !== 'string' || !directory.trim()) {
    throw new Error('Expected a player directory path.');
  }
  const candidate = resolve(directory);
  let info;
  try {
    info = await lstat(candidate);
  } catch (error) {
    if (error.code === 'ENOENT') {
      throw new Error(`Player directory does not exist: ${candidate}`);
    }
    throw error;
  }
  if (info.isSymbolicLink()) {
    throw new Error(`Refusing symlinked player directory: ${candidate}`);
  }
  if (!info.isDirectory()) {
    throw new Error(`Player path is not a directory: ${candidate}`);
  }
  const root = await realpath(candidate);
  try {
    await resolvePublicFile(root, 'index.html');
  } catch (error) {
    if (error.code === 'ENOENT') {
      throw new Error(`Player directory is missing index.html: ${root}`);
    }
    throw new Error(`Player directory has an invalid index.html: ${error.message}`);
  }
  return root;
}

export async function createViewerServer(directory, { port = DEFAULT_PORT } = {}) {
  const requestedPort = parsePort(port);
  const root = await resolvePlayerRoot(directory);

  const server = createServer(async (req, res) => {
    const localPort = req.socket?.localPort;
    const expectedHosts = localPort === 80 ? [HOST, `${HOST}:80`] : [`${HOST}:${localPort}`];
    if (!expectedHosts.includes(req.headers.host)) {
      await drainBounded(req);
      return sendText(req, res, 403, 'Forbidden\n', { Connection: 'close' });
    }
    if (req.method !== 'GET' && req.method !== 'HEAD') {
      await drainBounded(req);
      return sendText(req, res, 405, 'Method Not Allowed\n', {
        Allow: 'GET, HEAD',
        Connection: 'close',
      });
    }
    const parsed = parseRequestPath(req.url);
    if (parsed.status === 204) {
      res.writeHead(204, SECURITY_HEADERS);
      return res.end();
    }
    if (parsed.status !== 200) {
      return sendText(req, res, parsed.status, parsed.message);
    }
    try {
      const { file, size } = await resolvePublicFile(root, parsed.name);
      res.writeHead(200, {
        ...SECURITY_HEADERS,
        'Content-Type': parsed.contentType,
        'Content-Length': size,
      });
      if (req.method === 'HEAD') return res.end();
      await pipeline(createReadStream(file), res);
    } catch (error) {
      if (res.headersSent) {
        res.destroy();
        return;
      }
      if (error.statusCode === 403) {
        sendText(req, res, 403, 'Forbidden\n');
      } else {
        sendText(req, res, 404, 'Not Found\n');
      }
    }
  });

  try {
    server.listen(requestedPort, HOST);
    await once(server, 'listening');
  } catch (error) {
    if (server.listening) server.close();
    if (error.code === 'EADDRINUSE') {
      throw new Error(
        `Port ${requestedPort} is already in use on ${HOST}. Choose another port or pass 0 for an automatic port.`,
      );
    }
    if (error.code === 'EACCES') {
      throw new Error(`Permission denied binding ${HOST}:${requestedPort}. Choose another port.`);
    }
    throw error;
  }

  const address = server.address();
  const actualPort = typeof address === 'object' && address ? address.port : requestedPort;
  let closing;

  const close = () => {
    if (!closing) {
      closing = new Promise((resolveClose, rejectClose) => {
        if (!server.listening) return resolveClose();
        server.close((error) => (error ? rejectClose(error) : resolveClose()));
        server.closeIdleConnections?.();
        server.closeAllConnections?.();
      });
    }
    return closing;
  };

  return {
    host: HOST,
    port: actualPort,
    url: `http://${HOST}:${actualPort}/`,
    root,
    server,
    close,
  };
}

async function runCli(argv) {
  if (argv.includes('--help') || argv.includes('-h')) {
    console.log(USAGE);
    return;
  }
  const flag = argv.find((arg) => arg.startsWith('-'));
  if (flag) {
    throw new Error(`Unknown option "${flag}".\n\n${USAGE}`);
  }
  if (argv.length < 1 || argv.length > 2) {
    throw new Error(`Expected <player-dir> and optional [port].\n\n${USAGE}`);
  }
  const [directory, portArg] = argv;
  const instance = await createViewerServer(directory, { port: parsePort(portArg) });
  console.log(`Serving ${instance.root} at ${instance.url}`);
  console.log('Press Ctrl+C to stop.');

  let stopping = false;
  const shutdown = async () => {
    if (stopping) return;
    stopping = true;
    try {
      await instance.close();
    } catch (error) {
      console.error(`Shutdown error: ${error.message}`);
      process.exitCode = 1;
    }
  };

  const signals =
    process.platform === 'win32' ? ['SIGINT', 'SIGTERM'] : ['SIGINT', 'SIGTERM', 'SIGHUP'];
  for (const signal of signals) {
    process.once(signal, () => {
      void shutdown();
    });
  }
}

if (import.meta.main) {
  runCli(process.argv.slice(2)).catch((error) => {
    console.error(error.message);
    process.exitCode = 1;
  });
}
