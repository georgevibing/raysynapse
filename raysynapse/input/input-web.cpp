// Browser backend. The script below listens to DOM events and buffers them as rows of numbers, which are read once per
// frame. Gamepads have no events and are polled at that time.
//
// A page can provide its own touch controls: an element with data-input="Touch.stick" is a stick, and one with
// data-input="Touch.button1" is a button. While touched, the element has the class "down". A stick also gets the CSS
// variables --x and --y from -1 to 1.
#include "backend.hpp"

#include <algorithm>
#include <array>
#include <cstdio>

#include <emscripten/em_js.h>

// clang-format off
// Quoted names are not renamed by --closure 1.
EM_JS_DEPS(raysynapse_input, "$UTF8ToString,$stringToUTF8,$findEventTarget");
EM_JS(int, raysynapse_input_open, (const char* selector, const char* keyList), {
  const canvas = findEventTarget(selector); // Also resolves elements registered in specialHTMLTargets.
  if (!canvas) return -1;
  const CONTROL = 0, FOCUS = 1, PAD = 2, LOST = 3, CAPTURED = 4, POINTER = 5, CONTACT = 6, LABEL = 7, TEXT = 8, LIFTED = 9;
  const KEY = 1 << 8, MOUSE = 2 << 8, PADS = 3 << 8, TOUCH = 4 << 8, JOYSTICK = 5 << 8; // Kind in controls.hpp.
  const all = Module['raysynapseInput'] ||= [], stop = new AbortController(), mac = /Mac|iP(hone|ad|od)/.test(navigator.platform);
  const s = { rows: [], keys: new Map(), used: new Set(), held: new Map(), buttons: 0, pads: [], stop, canvas };
  const put = (type, a, b, x, y, z, at) => { if (s.rows.length < 7 * 8192) s.rows.push(type, a, b, x, y, z, at ?? performance.now()); };
  for (const pair of UTF8ToString(keyList).split(',')) {
    const [code, number] = pair.split('=');
    s.keys.set(code, +number);
  }
  // Alternative codes of Firefox and older browsers.
  for (const [other, code] of [['OSLeft', 'MetaLeft'], ['OSRight', 'MetaRight'], ['HangulMode', 'Lang1'], ['Hanja', 'Lang2']]) s.keys.set(other, s.keys.get(code));

  // ---- Keyboard ----
  const editing = (target) => target?.isContentEditable || ['INPUT', 'TEXTAREA', 'SELECT'].includes(target?.tagName);
  // Shortcuts with Ctrl, Alt or Cmd are left to the browser, unless the game uses that modifier.
  const ours = (event) => {
    if (event.getModifierState('AltGraph')) return true;
    const free = (on, ...sides) => !on || sides.includes(event.code) || sides.some((side) => s.held.has(s.keys.get(side)) && s.used.has(KEY | s.keys.get(side)));
    return free(event.ctrlKey, 'ControlLeft', 'ControlRight') && free(event.altKey, 'AltLeft', 'AltRight') && free(event.metaKey, 'MetaLeft', 'MetaRight', 'OSLeft', 'OSRight');
  };
  const lift = (key, at) => { if (s.held.delete(key)) put(CONTROL, 0, KEY | key, 0, 0, 0, at); };
  // Events from a shadow root are retargeted to its host. composedPath() has the original target, unless the root is
  // closed.
  const from = (event) => event.composedPath()[0] ?? event.target;
  const onCanvas = (event) => {
    const first = from(event), root = canvas.getRootNode();
    return first === canvas || (root.mode === 'closed' && first === root.host);
  };
  const listen = (target, names, call, options) => {
    for (const name of names.split(' ')) target.addEventListener(name, call, { signal: stop.signal, passive: false, ...options });
  };
  listen(window, 'keydown', (event) => {
    const key = s.keys.get(event.code);
    if (s.writing && !event.isComposing && !editing(from(event)) && (event.getModifierState('AltGraph') || !(event.ctrlKey || event.metaKey))) {
      const letters = event.key === 'Enter' ? '\n' : event.key === 'Backspace' ? '\b' : [...event.key].length === 1 ? event.key : null;
      if (letters) put(TEXT, letters.codePointAt(0), 0, 0, 0, 0);
      event.preventDefault();
    }
    if (key === undefined || event.isComposing || editing(from(event)) || !ours(event)) return;
    if (s.used.has(KEY | key)) event.preventDefault();
    if (event.key.length === 1 && !event.ctrlKey && !event.altKey && !event.shiftKey && !event.metaKey && event.key !== ' ' && !s.labels)
      put(LABEL, key, event.key.toUpperCase().codePointAt(0), 0, 0, 0);
    if (event.repeat || s.held.has(key)) return;
    // Windows sends a synthetic left Ctrl before AltGr.
    if (event.key === 'AltGraph' && event.timeStamp - s.held.get(s.keys.get('ControlLeft')) < 3) lift(s.keys.get('ControlLeft'), event.timeStamp);
    s.held.set(key, event.timeStamp);
    if (event.code === 'Escape') s.escaped = event.timeStamp;
    put(CONTROL, 0, KEY | key, 1, 0, 0, event.timeStamp);
  });
  listen(window, 'keyup', (event) => {
    const key = s.keys.get(event.code);
    if (key === undefined) return;
    lift(key, event.timeStamp);
    // macOS does not send keyup for other keys while Cmd is held.
    if (mac && /^(Meta|OS)/.test(event.code)) for (const other of [...s.held.keys()]) if (other < 0xE0) lift(other, event.timeStamp);
  });
  // Labels from the Keyboard API. Without it they are learned from the pressed keys.
  const readLabels = () => navigator['keyboard']?.['getLayoutMap']?.().then((map) => {
    s.labels = true;
    for (const [code, text] of map) if (s.keys.has(code) && text !== ' ') put(LABEL, s.keys.get(code), text.toUpperCase().codePointAt(0), 0, 0, 0);
  }).catch(() => {});
  readLabels();

  // ---- Mouse ----
  const place = (event) => {
    const box = canvas.getBoundingClientRect();
    return [(event.clientX - box.left) * canvas.width / (box.width || 1), (event.clientY - box.top) * canvas.height / (box.height || 1)];
  };
  const locked = s.locked = () => {
    const root = canvas.getRootNode();
    return root.pointerLockElement === undefined ? document.pointerLockElement === (root.host ?? canvas) : root.pointerLockElement === canvas;
  };
  s.lock = () => {
    if (locked() || s.asking || !canvas.requestPointerLock) return;
    s.asking = true;
    const done = () => { s.asking = false; };
    const plain = () => { s.raw = false; const wait = canvas.requestPointerLock(); wait?.then ? wait.then(done, done) : done(); };
    let wait;
    s.raw = true;
    try { wait = canvas.requestPointerLock({ 'unadjustedMovement': true }); } catch { return plain(); }
    // Without a promise the browser ignores unadjustedMovement.
    if (!wait?.then) return s.raw = false, done();
    wait.then(done, (error) => error.name === 'NotSupportedError' ? plain() : done());
  };
  listen(document, 'pointerlockchange', () => {
    const on = locked();
    if (on) s.lockedOnce = true;
    if (!on && !s.lockedOnce) return;
    put(CAPTURED, on ? 1 : 0, s.raw ? 1 : 0, 0, 0, 0);
    if (on) return;
    s.lockedOnce = false;
    letButtonsGo();
    // Browsers do not send the Escape key that ended the pointer lock, so it is added here.
    if (s.want && document.hasFocus() && !(performance.now() - s.escaped < 200)) {
      const key = KEY | s.keys.get('Escape');
      put(CONTROL, 0, key, 1, 0, 0), put(CONTROL, 0, key, 0, 0, 0);
    }
  });
  const button = (number) => number < 0 || number > 7 ? 0 : [1, 3, 2, 4, 5, 6, 7, 8][number];
  const setButton = (number, down, at) => {
    if (!button(number) || !!(s.buttons >> number & 1) === down) return;
    s.buttons ^= 1 << number;
    put(CONTROL, 1, MOUSE | button(number), down ? 1 : 0, 0, 0, at);
  };
  const letButtonsGo = (at) => { for (let i = 0; i < 8; ++i) setButton(i, false, at); };
  const fromPen = (event) => event.timeStamp - s.pen < 1000;
  listen(canvas, 'mousedown', (event) => {
    if (event.button === 1) event.preventDefault(); // Prevents automatic scrolling on Windows.
    if (fromPen(event)) return;
    if (s.want && !locked()) return s.lock(); // This click only requests the pointer lock.
    setButton(event.button, true, event.timeStamp);
  });
  listen(window, 'mouseup', (event) => {
    if (event.button > 2 && s.buttons >> event.button & 1) event.preventDefault(); // Prevents navigation with the back and forward buttons.
    setButton(event.button, false, event.timeStamp);
  });
  listen(window, 'mousemove', (event) => {
    if (fromPen(event)) return;
    // Buttons that were released outside of the page.
    for (const [number, bit] of [[0, 1], [1, 4], [2, 2], [3, 8], [4, 16]]) if (!(event.buttons & bit)) setButton(number, false, event.timeStamp);
    if (locked()) put(CONTROL, 1, MOUSE | 13, event.movementX, -event.movementY, 0, event.timeStamp);
    else {
      const [x, y] = place(event);
      if (s.buttons && s.last) put(CONTROL, 1, MOUSE | 14, event.clientX - s.last[0], s.last[1] - event.clientY, 0, event.timeStamp);
      s.last = [event.clientX, event.clientY];
      put(POINTER, onCanvas(event) || s.buttons ? 1 : 0, 0, x, y, 0, event.timeStamp);
    }
  });
  listen(document, 'mouseleave', () => put(POINTER, 0, 0, 0, 0, 0));
  listen(canvas, 'wheel', (event) => {
    const mode = event.deltaMode; // Firefox converts the deltas to pixels unless deltaMode is read first.
    event.preventDefault();
    if (event['momentum']) return; // Inertial scrolling after the gesture has ended.
    const notch = mode === 1 ? 3 : mode === 2 ? 1 : mac ? 40 : 100;
    put(CONTROL, 1, MOUSE | 15, event.deltaX / notch, -event.deltaY / notch, 0, event.timeStamp);
  });
  listen(canvas, 'contextmenu auxclick dragstart', (event) => event.preventDefault());

  // ---- Touch and pen ----
  // A touch on the left half of the canvas moves the virtual stick, when the page has one. Other touches rotate the
  // view.
  const fingers = new Map(), CODES = { 'Touch.stick': 10, 'Touch.tap': 1 };
  for (let i = 1; i <= 8; ++i) CODES['Touch.button' + i] = i + 1;
  const moveStick = (finger, event) => {
    let x = (event.clientX - finger.cx) / finger.radius, y = (finger.cy - event.clientY) / finger.radius;
    const over = Math.max(1, Math.hypot(x, y));
    x /= over, y /= over;
    finger.element.style.setProperty('--x', x), finger.element.style.setProperty('--y', -y);
    put(CONTROL, 2, TOUCH | 10, x, y, 0, event.timeStamp);
  };
  const follow = (element, id) => { try { element.setPointerCapture(id); } catch { /* It has lifted already. */ } };
  const held = (code) => [...fingers.values()].some((finger) => finger.code === code);
  const lower = (event, element) => {
    const code = element ? CODES[element.dataset['input']] : 0, box = element?.getBoundingClientRect();
    const finger = { element, code, x: event.clientX, y: event.clientY, at: event.timeStamp, far: 0 };
    if (code === 10) {
      if (held(10)) return; // The stick follows the first finger only.
      Object.assign(finger, { cx: box.left + box.width / 2, cy: box.top + box.height / 2, radius: box.width / 2 || 1 });
    }
    else if (code && !held(code)) put(CONTROL, 2, TOUCH | code, 1, 0, 0, event.timeStamp);
    element?.classList.add('down');
    fingers.set(event.pointerId, finger);
    if (code === 10) moveStick(finger, event);
  };
  const touches = (event) => event.pointerType === 'touch' || event.pointerType === 'pen';
  const contact = (event, up) => {
    if (event.pointerType === 'pen') s.pen = event.timeStamp;
    const [x, y] = place(event);
    // Devices without a pressure sensor always report 0.5.
    put(CONTACT, event.pointerId, (up ? 2 : 1) | (event.pointerType === 'pen' ? 4 : 0), x, y, event.pressure === .5 ? 0 : event.pressure, event.timeStamp);
  };
  listen(canvas, 'pointerdown', (event) => {
    canvas.focus({ preventScroll: true });
    if (!touches(event)) return;
    follow(canvas, event.pointerId);
    contact(event, false);
    const drawn = '[data-input="Touch.stick"]', stick = document.querySelector(drawn) ?? canvas.getRootNode().querySelector?.(drawn);
    if (stick && !stick.closest('[hidden]') && event.clientX < innerWidth / 2 && !held(10)) {
      // The stick is centred on the touch.
      const box = stick.getBoundingClientRect(), radius = box.width / 2 || 1;
      fingers.set(event.pointerId, { element: stick, code: 10, floats: true, cx: event.clientX, cy: event.clientY, radius, x: event.clientX, y: event.clientY, at: event.timeStamp, far: 0 });
      Object.assign(stick.style, { left: (event.clientX - radius) + 'px', top: (event.clientY - radius) + 'px', bottom: 'auto', right: 'auto' });
      stick.classList.add('down');
    } else lower(event, null);
  });
  listen(document, 'pointerdown', (event) => {
    const element = from(event).closest?.('[data-input]');
    if (!element || !CODES[element.dataset['input']]) return;
    event.preventDefault();
    follow(element, event.pointerId);
    lower(event, element);
  });
  listen(document, 'contextmenu', (event) => { if (from(event).closest?.('[data-input]')) event.preventDefault(); });
  listen(document, 'pointermove', (event) => {
    if (touches(event) && onCanvas(event) && (event.buttons || fingers.has(event.pointerId))) contact(event, false);
    const finger = fingers.get(event.pointerId);
    if (!finger) return;
    const dx = event.clientX - finger.x, dy = finger.y - event.clientY;
    finger.x = event.clientX, finger.y = event.clientY, finger.far += Math.hypot(dx, dy);
    if (finger.code === 10) moveStick(finger, event);
    else if (!finger.code) put(CONTROL, 2, TOUCH | 11, dx, dy, 0, event.timeStamp);
  });
  const rest = (finger) => {
    finger.element?.classList.remove('down');
    if (finger.code !== 10) return;
    finger.element.style.setProperty('--x', 0), finger.element.style.setProperty('--y', 0);
    if (finger.floats) for (const side of ['left', 'top', 'bottom', 'right']) finger.element.style.removeProperty(side);
  };
  const raise = (event) => {
    const finger = fingers.get(event.pointerId);
    if (touches(event) && onCanvas(event)) contact(event, true);
    if (!finger) return;
    fingers.delete(event.pointerId);
    if (finger.code && held(finger.code)) return; // Another finger still holds this button.
    rest(finger);
    if (finger.code === 10) put(CONTROL, 2, TOUCH | 10, 0, 0, 0, event.timeStamp);
    else if (finger.code) put(CONTROL, 2, TOUCH | finger.code, 0, 0, 0, event.timeStamp);
    if ((!finger.code || finger.floats) && event.type === 'pointerup') put(LIFTED, (event.timeStamp - finger.at) / 1000, finger.far, 0, 0, 0, event.timeStamp);
  };
  listen(document, 'pointerup pointercancel lostpointercapture', raise);
  // Safari on iOS zooms, selects and navigates in spite of the styles below. Requires a listener that is not passive.
  listen(canvas, 'touchstart', (event) => event.preventDefault());
  Object.assign(canvas.style, { touchAction: 'none', userSelect: 'none', webkitUserSelect: 'none', webkitTouchCallout: 'none' });

  // ---- Gamepads ----
  const family = (id) => /054c|dualsense|dualshock|playstation|ps[345]/i.test(id) ? 2 : /057e|nintendo|joy-?con|switch|pro controller/i.test(id) ? 3
    : /28de|steam/i.test(id) ? 4 : /045e|xbox|xinput|x-box/i.test(id) ? 1 : 0;
  // Indices of the standard gamepad mapping. Triggers are 11 and 12 in controls.hpp.
  const STANDARD = [1, 2, 3, 4, 9, 10, 11, 12, 16, 15, 13, 14, 5, 6, 7, 8, 17];
  const RAWSONY = [3, 1, 2, 4, 9, 10, 11, 12, 16, 15, 13, 14, 17, 19];
  s.readPads = () => {
    let list = [];
    try { list = navigator.getGamepads?.() ?? []; } catch { /* A page that embeds this one can forbid gamepads. */ }
    // Hidden pages, and Safari in the background, keep reporting the last values.
    const away = document.hidden || (s.focused && !document.hasFocus());
    for (let i = 0; i < 16; ++i) {
      const pad = away ? null : list[i];
      let known = s.pads[i];
      if (known && (away || !pad?.connected || known.id !== pad.id)) {
        if (away) { known.values.clear(), known.wait = true; continue; }
        put(LOST, i, 0, 0, 0, 0), known = s.pads[i] = null;
      }
      if (!pad?.connected) continue;
      if (!known) {
        const sony = pad.mapping !== 'standard' && family(pad.id) === 2 && pad.buttons.length === 14 && pad.axes.length >= 6;
        known = s.pads[i] = { id: pad.id, values: new Map(), standard: pad.mapping === 'standard', sony, family: family(pad.id), hats: new Set(), actuator: pad['vibrationActuator'] };
        known.effects = known.actuator?.['effects'] ?? (known.actuator ? ['dual-rumble'] : []);
        put(PAD, i, 0, 0, 0, 0);
      }
      known.actuator = pad['vibrationActuator'];
      const at = performance.now(), waiting = known.wait;
      known.wait = false;
      const say = (code, x, y) => {
        const old = known.values.get(code);
        // Buttons that were pressed while the page had no focus are ignored until they are released.
        if (old?.[2]) { if (!(x > .3)) old[2] = false, old[0] = 0; return; }
        if (old ? old[0] === x && old[1] === y : !x && !y) return;
        const skip = waiting && !old && x > .3 && code !== (PADS | 32) && code !== (PADS | 33) && code < JOYSTICK + 128;
        known.values.set(code, [x, y, skip]);
        if (!skip) put(CONTROL, 16 + i, code, x, y, 0, at);
      };
      const { buttons, axes } = pad;
      if (known.standard || known.sony) {
        const order = known.standard ? STANDARD : RAWSONY;
        buttons.forEach((b, n) => {
          let code = order[n];
          if (known.standard && n > 16) code = buttons.length > 20 && known.family !== 2 && known.family !== 3 ? 20 + n - 17 : n === 17 ? (known.family === 2 ? 19 : 18) : n < 22 ? 20 + n - 18 : 0;
          if (code && code < 24) say(PADS | code, code === 11 || code === 12 ? Math.max(b.value, b.pressed && !b.value ? 1 : 0) : b.pressed ? 1 : 0, 0);
        });
        say(PADS | 32, axes[0] ?? 0, -(axes[1] ?? 0));
        say(PADS | 33, axes[2] ?? 0, -(axes[known.standard ? 3 : 5] ?? 0));
        if (known.sony && axes.length > 9) hat(axes[9], (n, down) => say(PADS | (5 + n), down, 0));
      } else {
        buttons.slice(0, 120).forEach((b, n) => say(JOYSTICK | n, b.pressed || b.value > .5 ? 1 : 0, 0));
        axes.slice(0, 32).forEach((v, n) => {
          if (Math.abs(v) > 1.01) known.hats.add(n);
          if (known.hats.has(n)) hat(v, (side, down) => say(JOYSTICK | (124 + side), down, 0));
          else say(JOYSTICK | (128 + n), v, 0);
        });
      }
    }
  };
  // A hat switch on one axis: eight directions clockwise from up. Reports up, down, left and right.
  const hat = (v, tell) => {
    const step = v > 1.01 || v < -1.01 ? -1 : Math.round((v + 1) * 3.5);
    tell(0, step === 7 || step === 0 || step === 1 ? 1 : 0), tell(1, step >= 3 && step <= 5 ? 1 : 0);
    tell(2, step >= 5 && step <= 7 ? 1 : 0), tell(3, step >= 1 && step <= 3 ? 1 : 0);
  };

  // ---- Loss of focus ----
  // Releases are not received without the focus.
  const leave = () => {
    s.held.clear(), s.buttons = 0, s.last = null;
    for (const finger of fingers.values()) rest(finger);
    fingers.clear();
    for (const pad of s.pads) if (pad) pad.values.clear(), pad.wait = true; // The state was reset, so all values are reported again.
    put(FOCUS, 0, 0, 0, 0, 0);
  };
  listen(window, 'blur pagehide', leave);
  listen(window, 'focus', () => { s.focused = true, readLabels(); });
  listen(document, 'visibilitychange', () => { if (document.hidden) leave(); });
  s.focused = document.hasFocus();
  return all.push(s) - 1;
});
EM_JS(void, raysynapse_input_close, (int id), {
  const s = Module['raysynapseInput'][id];
  s.stop.abort();
  if (s.locked()) document.exitPointerLock();
  for (const pad of s.pads) pad?.actuator?.['reset']?.()?.catch?.(() => {});
  Module['raysynapseInput'][id] = null;
});
// Copies rows of seven numbers and returns their count. `now` is performance.now() in milliseconds.
EM_JS(int, raysynapse_input_read, (int id, double* rows, int room, double* now), {
  const s = Module['raysynapseInput'][id];
  s.readPads();
  const count = Math.min(room, s.rows.length / 7);
  HEAPF64.set(s.rows.slice(0, count * 7), rows >> 3);
  s.rows.splice(0, count * 7);
  HEAPF64[now >> 3] = performance.now();
  return count;
});
// Bits: 1 rumble, 2 trigger rumble, 4 standard mapping. The family is stored above them.
EM_JS(int, raysynapse_input_pad, (int id, int index, char* name, int room), {
  const pad = Module['raysynapseInput'][id].pads[index];
  if (!pad) return 0;
  stringToUTF8(pad.id, name, room);
  return (pad.effects.includes('dual-rumble') ? 1 : 0) | (pad.effects.includes('trigger-rumble') ? 2 : 0) | (pad.standard || pad.sony ? 4 : 0) | pad.family << 3;
});
EM_JS(void, raysynapse_input_rumble, (int id, int index, float low, float high, float left, float right, float seconds), {
  const pad = Module['raysynapseInput'][id].pads[index], actuator = pad?.actuator;
  if (!actuator) return;
  const quiet = (wait) => wait?.catch?.(() => {}); // Rejections are expected when the gamepad is disconnected or the page is hidden.
  try {
    if (!seconds) return quiet(actuator['reset']?.());
    const triggers = (left || right) && pad.effects.includes('trigger-rumble');
    quiet(actuator['playEffect'](triggers ? 'trigger-rumble' : 'dual-rumble', { 'duration': seconds * 1000, 'strongMagnitude': low, 'weakMagnitude': high,
      ...(triggers ? { 'leftTrigger': left, 'rightTrigger': right } : {}) }));
  } catch { /* The same. */ }
});
EM_JS(void, raysynapse_input_capture, (int id, int on), {
  const s = Module['raysynapseInput'][id];
  s.want = !!on;
  if (!on && s.locked()) document.exitPointerLock();
});
EM_JS(void, raysynapse_input_use, (int id, int control), { Module['raysynapseInput'][id].used.add(control); });
EM_JS(void, raysynapse_input_write, (int id, int on), { Module['raysynapseInput'][id].writing = !!on; });
// clang-format on

namespace raysynapse::input::detail {
namespace {
// Message types used in the script above.
static_assert(int(Kind::key) == 1 && int(Kind::mouse) == 2 && int(Kind::pad) == 3 && int(Kind::touch) == 4 && int(Kind::joystick) == 5);
static_assert(int(Mouse::left) == 1 && int(Mouse::middle) == 3 && int(Mouse::move) == 13 && int(Mouse::drag) == 14 && int(Mouse::wheel) == 15);
static_assert(int(Pad::south) == 1 && int(Pad::up) == 5 && int(Pad::leftBumper) == 9 && int(Pad::leftTrigger) == 11 &&
              int(Pad::leftStickPress) == 13 && int(Pad::start) == 15 && int(Pad::guide) == 17 && int(Pad::share) == 18 &&
              int(Pad::touchpad) == 19 && int(Pad::paddle1) == 20 && int(Pad::leftStick) == 32 && int(Pad::rightStick) == 33);
static_assert(int(Touch::tap) == 1 && int(Touch::button1) == 2 && int(Touch::stick) == 10 && int(Touch::look) == 11);
static_assert(int(Family::xbox) == 1 && int(Family::playstation) == 2 && int(Family::nintendo) == 3 && int(Family::steam) == 4);

std::string utf8(char32_t c) {
    std::string out;
    appendUtf8(out, c);
    return out;
}
// "Vendor: 054c Product: 0ce6" in some browsers, "054c-0ce6-" in others, missing in the rest.
std::uint16_t hex(std::string_view text) {
    unsigned out = 0;
    for (const char c : text.substr(0, 4)) {
        const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (digit < 0)
            break;
        out = out * 16 + unsigned(digit);
    }
    return std::uint16_t(out);
}
void readNumbers(DeviceInfo& info, std::string_view id) {
    constexpr std::string_view vendor = "Vendor: ", product = "Product: ";
    if (const auto v = id.find(vendor), p = id.find(product); v != id.npos && p != id.npos) {
        info.vendor = hex(id.substr(v + vendor.size()));
        info.product = hex(id.substr(p + product.size()));
        info.name = id.substr(0, id.rfind('(', v));
    } else if (const auto first = id.find('-'); first != id.npos && first > 0 && first <= 4) {
        const auto second = id.find('-', first + 1);
        if (second != id.npos && second - first <= 5 && hex(id)) {
            info.vendor = hex(id);
            info.product = hex(id.substr(first + 1));
            info.name = id.substr(second + 1);
        }
    }
    if (info.name.empty())
        info.name = id.substr(0, id.find(" (STANDARD"));
    while (info.name.ends_with(' '))
        info.name.pop_back();
}

class Page final : public Backend {
    static constexpr int room = 1024;
    int id;
    std::array<Device, 16> pads{};
    std::vector<double> rows = std::vector<double>(room * 7);

  public:
    Page(Devices& devices, int id) : Backend(devices), id(id) {}
    ~Page() override { raysynapse_input_close(id); }
    void capture(bool on) override { raysynapse_input_capture(id, on); }
    void use(Control control) override {
        if (control)
            raysynapse_input_use(id, int(control.kind) << 8 | control.code);
    }
    void write(bool on) override { raysynapse_input_write(id, on); }
    void rumble(Device device, const Rumble& r) override {
        if (const auto found = std::ranges::find(pads, device); found != pads.end())
            raysynapse_input_rumble(id, int(found - pads.begin()), r.low, r.high, r.leftTrigger, r.rightTrigger, r.seconds);
    }
    void poll() override {
        double page = 0;
        const int count = raysynapse_input_read(id, rows.data(), room, &page);
        const double here = clock();
        for (int i = 0; i < count; ++i) {
            const double* row = rows.data() + i * 7;
            const int a = int(row[1]), b = int(row[2]);
            const glm::vec2 v{float(row[3]), float(row[4])};
            switch (int(row[0])) {
            case 0: {
                const Device from = a == 0 ? devices.keyboard() : a == 1 ? devices.mouse() : a == 2 ? devices.touch() : a < 32 ? pads[std::size_t(a - 16)] : Device{};
                devices.post(from, Control(Kind(b >> 8), std::uint8_t(b & 255)), v, std::clamp(here - (page - row[6]) / 1000, lastPoll(), here));
                break;
            }
            case 1: devices.focusLost(); break;
            case 2: connect(a); break;
            case 3: devices.disconnect(pads[std::size_t(a)]); break;
            case 4: captured(a != 0); break;
            case 5: pointer(a ? std::optional(v) : std::nullopt); break;
            case 6: touch(std::uint32_t(a), b, v, float(row[5])); break;
            case 7: label(Key(a), utf8(char32_t(b))); break;
            case 8: typed(char32_t(a)); break;
            case 9: lifted(row[1], float(row[2]), std::clamp(here - (page - row[6]) / 1000, lastPoll(), here)); break;
            }
        }
    }

  private:
    void connect(int index) {
        std::array<char, 160> name{};
        const int bits = raysynapse_input_pad(id, index, name.data(), int(name.size()));
        DeviceInfo info;
        info.kind = bits & 4 ? DeviceKind::pad : DeviceKind::joystick;
        info.family = Family(bits >> 3);
        info.rumble = (bits & 1) != 0;
        info.triggerRumble = (bits & 2) != 0;
        readNumbers(info, name.data());
        pads[std::size_t(index)] = devices.connect(info);
    }
    void touch(std::uint32_t finger, int bits, glm::vec2 at, float pressure) {
        auto& list = contacts();
        std::erase_if(list, [&](const Contact& contact) { return contact.id == finger; });
        if (bits & 1)
            list.push_back({finger, at, pressure, (bits & 4) != 0});
    }
};
} // namespace

std::unique_ptr<Backend> openBackend(Devices& devices, const Window& window) {
    std::string list;
    for (const auto& key : keys)
        list += (list.empty() ? "" : ",") + std::string(key.code) + "=" + std::to_string(int(key.key));
    const int id = raysynapse_input_open(window.canvas.c_str(), list.c_str());
    if (id < 0) {
        std::fputs(("Input: Window::canvas \"" + window.canvas + "\" matches no element of the page. No device is read\n").c_str(), stderr);
        return nullptr;
    }
    return std::make_unique<Page>(devices, id);
}
} // namespace raysynapse::input::detail
