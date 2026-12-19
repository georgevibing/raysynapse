const RIGS = ['relay.rig', 'spare.rig'];
const MAX_W = 2048, MAX_H = 1152;
if (new URLSearchParams(location.search).has('clean')) document.documentElement.classList.add('clean');

const $ = (id) => document.getElementById(id);
const canvas = $('view'), statusPill = $('status'), statusText = $('status-text');
const fatalBox = $('fatal'), fatalTitle = $('fatal-title'), fatalDetail = $('fatal-detail'), fatalHint = $('fatal-hint');

let mod = null, active = 0, started = false, fatal = false, raf = 0, lastTime = 0;
let loadSeq = 0, loadAbort = null, drag = null, hover = null;
let lastCppStatus = '', lastFlying = false, shownText = '', shownTone = '';
let note = '', noteTone = '', noteUntil = 0;
window.errors = [];

const errMsg = (e) => (e instanceof Error ? e.message : String(e ?? 'Unknown error'));
const readStatus = () => {
  try { const p = mod?._status?.(); return p ? String(mod.UTF8ToString(p) ?? '').trim() : ''; } catch { return ''; }
};

function setStatus(text, tone = '', ms = 0) {
  if (ms > 0) { note = text; noteTone = tone; noteUntil = performance.now() + ms; }
  const next = text || RIGS[active];
  if (next === shownText && tone === shownTone) return;
  shownText = next; shownTone = tone;
  statusText.textContent = next;
  statusPill.classList.toggle('warn', tone === 'warn');
}

function syncHud() {
  if (!mod || fatal) return;
  const flying = Boolean(mod._flying());
  if (flying !== lastFlying) {
    lastFlying = flying; drag = null; hover = null;
    canvas.classList.remove('dragging');
    document.body.classList.toggle('flying', flying);
    if (!flying && document.pointerLockElement === canvas) document.exitPointerLock?.();
  }
  const st = readStatus();
  if (st !== lastCppStatus) lastCppStatus = st;
  if (note && performance.now() < noteUntil) setStatus(note, noteTone);
  else { note = ''; setStatus(lastCppStatus || RIGS[active]); }
}

function fail(title, detail, hint = 'Serve over HTTP/HTTPS in a hardware WebGPU browser with relay.js, relay.wasm, relay.data and both .rig files beside index.html.') {
  if (fatal) return;
  fatal = true; loadAbort?.abort();
  if (raf) { cancelAnimationFrame(raf); raf = 0; }
  drag = null; hover = null;
  if (document.pointerLockElement === canvas) document.exitPointerLock?.();
  const msg = errMsg(detail);
  window.errors.push(msg);
  fatalTitle.textContent = title; fatalDetail.textContent = msg; fatalHint.textContent = hint;
  fatalBox.hidden = false;
}

function frameSize(fallback = false) {
  const r = canvas.getBoundingClientRect();
  const rw = r.width || (fallback ? window.innerWidth || 1280 : 0);
  const rh = r.height || (fallback ? window.innerHeight || 720 : 0);
  if (rw <= 0 || rh <= 0) return [0, 0];
  const dpr = Math.max(1, Math.min(4, window.devicePixelRatio || 1));
  const rawW = Math.max(1, Math.round(rw * dpr)), rawH = Math.max(1, Math.round(rh * dpr));
  const s = Math.min(1, MAX_W / rawW, MAX_H / rawH);
  return [Math.max(1, Math.floor(rawW * s)), Math.max(1, Math.floor(rawH * s))];
}

async function initWebGPU() {
  if (typeof WebAssembly !== 'object') throw new Error('WebAssembly is unavailable in this browser.');
  if (!('gpu' in navigator) || !navigator.gpu)
    throw new Error(window.isSecureContext
      ? 'WebGPU is unavailable. Use a WebGPU-capable browser with hardware acceleration enabled.'
      : 'WebGPU requires a secure context (https:// or http://localhost), not file://.');
  const adapter = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' })
    || await navigator.gpu.requestAdapter();
  if (!adapter) throw new Error('No compatible WebGPU graphics adapter was found.');
  if (adapter.info?.isFallbackAdapter === true || adapter.isFallbackAdapter === true)
    throw new Error('Hardware WebGPU is required; software fallback adapters are unsupported.');
  const requiredFeatures = adapter.features?.has('texture-compression-bc') ? ['texture-compression-bc'] : [];
  const requiredLimits = {};
  for (const [k, cap] of [['maxBufferSize', 536870912], ['maxStorageBufferBindingSize', 134217728], ['maxTextureDimension2D', 8192]]) {
    const v = adapter.limits?.[k];
    if (typeof v === 'number' && v > 0) requiredLimits[k] = Math.min(v, cap);
  }
  let device;
  try { device = await adapter.requestDevice({ requiredFeatures, requiredLimits }); }
  catch { try { device = await adapter.requestDevice({ requiredFeatures }); } catch { device = await adapter.requestDevice(); } }
  device.addEventListener('uncapturederror', (e) => fail('WebGPU Error', e?.error?.message || 'Uncaptured WebGPU error.'));
  device.lost.then((info) => { if (info?.reason !== 'destroyed') fail('WebGPU Device Lost', info?.message || 'Graphics device was lost.'); });
  return device;
}

async function loadRig(idx, { startup = false, keepPlayback = false } = {}) {
  const file = RIGS[idx];
  if (!file || !mod || fatal) return false;
  const seq = ++loadSeq;
  loadAbort?.abort();
  const ac = loadAbort = new AbortController();
  if (!startup) setStatus(`Loading ${file}…`, '', 10000);
  try {
    const res = await fetch(`./${file}`, { cache: 'no-store', redirect: 'error', signal: ac.signal });
    if (seq !== loadSeq || fatal) return false;
    if (!res.ok) throw new Error(`HTTP ${res.status} fetching ${file}`);
    if (Number(res.headers.get('content-length')) > 64 * 1024 * 1024) throw Error('Rig exceeds 64 MiB.');
    const bytes = new Uint8Array(await res.arrayBuffer());
    if (bytes.length > 64 * 1024 * 1024) throw Error('Rig exceeds 64 MiB.');
    if (seq !== loadSeq || fatal) return false;
    if (!bytes.byteLength) throw new Error(`${file} is empty`);
    mod.FS.writeFile(`/${file}`, bytes);
    // Keep playing during fetch. Transfer the live pose at installation time.
    const ok = Boolean(mod._loadRig(idx, Number(keepPlayback)));
    lastTime = 0;
    if (!ok) throw new Error(readStatus() || `${file} rejected`);
    active = idx; note = ''; lastCppStatus = readStatus();
    setStatus(lastCppStatus || `Loaded ${file}`);
    return true;
  } catch (err) {
    if (seq !== loadSeq || fatal) return false;
    if (startup) throw err;
    if (err instanceof WebAssembly.RuntimeError) { fail('Renderer Stopped', err); return false; }
    setStatus(`Kept ${RIGS[active]} · ${errMsg(err)}`, 'warn', 4500);
    return false;
  }
}

const vkOf = (e) => e.code === 'Space' ? 32 : e.code === 'Tab' ? 9 : (e.code === 'Backquote' || e.key === '`') ? 192
  : /^Key[A-Z]$/.test(e.code) ? e.code.charCodeAt(3) : /^Digit[0-9]$/.test(e.code) ? e.code.charCodeAt(5) : 0;

function wireEvents() {
  const safe = (fn) => { try { fn(); } catch (err) { fail('Renderer Stopped', err); } };
  const release = (e) => {
    if (!drag || drag.id !== e.pointerId) return;
    drag = null; canvas.classList.remove('dragging');
    try { if (canvas.hasPointerCapture?.(e.pointerId)) canvas.releasePointerCapture(e.pointerId); } catch {}
  };
  const onBlur = () => {
    drag = null; hover = null; lastTime = 0; canvas.classList.remove('dragging');
    if (document.pointerLockElement === canvas) document.exitPointerLock?.();
    if (started && !fatal && mod) safe(() => mod._blur());
  };
  window.addEventListener('keydown', (e) => {
    if (!started || fatal || !mod || e.isComposing || e.ctrlKey || e.metaKey || e.altKey) return;
    const vk = vkOf(e);
    if (!vk) return;
    e.preventDefault();
    if (vk === 9) { if (!e.repeat) void loadRig(active ^ 1); return; }
    if (vk === 85) { if (!e.repeat) void loadRig(active, { keepPlayback: e.shiftKey }); return; }
    if (e.repeat && vk !== 74 && vk !== 76) return;
    note = ''; safe(() => { if (!mod._key(vk, 1)) throw Error(readStatus()); syncHud(); });
  });
  window.addEventListener('keyup', (e) => {
    const vk = started && !fatal && mod ? vkOf(e) : 0;
    if (vk && vk !== 9 && vk !== 85) safe(() => mod._key(vk, 0));
  });
  canvas.addEventListener('pointerdown', (e) => {
    if (!started || fatal || !mod) return;
    safe(() => {
      if (mod._flying() && e.pointerType === 'mouse') {
        if (e.button === 0 && document.pointerLockElement !== canvas) Promise.resolve(canvas.requestPointerLock?.()).catch(() => {});
        return;
      }
      if (e.pointerType === 'mouse' && e.button !== 0) return;
      canvas.setPointerCapture?.(e.pointerId);
      drag = { id: e.pointerId, x: e.clientX, y: e.clientY };
      canvas.classList.add('dragging');
    });
  });
  canvas.addEventListener('pointermove', (e) => {
    if (!started || fatal || !mod) return;
    safe(() => {
      if (mod._flying() && e.pointerType === 'mouse') {
        if (document.pointerLockElement === canvas) return;
        const dx = hover ? e.clientX - hover.x : 0, dy = hover ? e.clientY - hover.y : 0;
        hover = { x: e.clientX, y: e.clientY };
        if (dx || dy) mod._look(dx, dy);
        return;
      }
      if (!drag || drag.id !== e.pointerId) return;
      const dx = e.clientX - drag.x, dy = e.clientY - drag.y;
      drag.x = e.clientX; drag.y = e.clientY;
      if (dx || dy) mod._look(dx, dy);
    });
  });
  canvas.addEventListener('mousemove', (e) => {
    if (started && !fatal && mod && document.pointerLockElement === canvas)
      safe(() => { if (mod._flying() && (e.movementX || e.movementY)) mod._look(e.movementX || 0, e.movementY || 0); });
  });
  for (const ev of ['pointerup', 'pointercancel', 'lostpointercapture']) canvas.addEventListener(ev, release);
  canvas.addEventListener('pointerleave', () => { hover = null; });
  document.addEventListener('pointerlockchange', () => { hover = null; });
  window.addEventListener('blur', onBlur);
  document.addEventListener('visibilitychange', () => { if (document.hidden) onBlur(); });
}

function tick(now) {
  raf = 0;
  if (fatal || !mod) return;
  try {
    const dt = lastTime > 0 ? Math.min(Math.max((now - lastTime) / 1000, 0), 0.1) : 0;
    lastTime = now;
    const [w, h] = frameSize();
    if (w > 0 && h > 0) {
      if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; }
      if (!mod._frame(dt, w, h)) { fail('Render Failed', readStatus() || 'Frame submission failed.'); return; }
      syncHud();
    }
  } catch (err) { fail('Renderer Stopped', err); return; }
  if (!fatal) raf = requestAnimationFrame(tick);
}

async function start() {
  wireEvents();
  const device = await initWebGPU();
  setStatus('Loading WebAssembly…');
  const m = await import('./relay.js');
  const createRelay = typeof m.default === 'function' ? m.default : m.createRelay;
  if (typeof createRelay !== 'function') throw new Error('relay.js did not export createRelay.');
  mod = await createRelay({ canvas, preinitializedWebGPUDevice: device, printErr: (t) => t && console.error('[relay]', t) });
  for (const fn of ['_init', '_loadRig', '_status', '_frame', '_key', '_look', '_blur', '_flying', 'UTF8ToString'])
    if (typeof mod?.[fn] !== 'function') throw new Error(`relay.js is missing ${fn}.`);
  if (typeof mod.FS?.writeFile !== 'function') throw new Error('relay.js is missing FS.writeFile.');
  const [w, h] = frameSize(true);
  canvas.width = w; canvas.height = h;
  if (!mod._init(w, h)) throw new Error(readStatus() || 'Renderer initialization failed.');
  if (!(await loadRig(0, { startup: true }))) return;
  if (!mod._frame(0, w, h)) throw new Error(readStatus() || 'Initial frame failed.');
  await device.queue.onSubmittedWorkDone();
  if (fatal || window.errors.length) throw new Error(window.errors[0] || 'WebGPU validation error.');
  started = true; syncHud();
  raf = requestAnimationFrame(tick);
}

const ready = start();
ready.catch((err) => fail('Cannot Start Relay', err));
window.ready = ready;
