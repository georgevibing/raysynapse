// Emscripten --pre-js. Keep outstanding charges keyed by actual GPUDevice,
// even after a pipeline or module is destroyed. No callbacks into Wasm.
((module) => {
  const name = Symbol.for('raysynapse.webgpu.overlay-reservations.v1');
  globalThis[name] ??= new WeakMap();
  const registry = globalThis[name];
  const device = module.preinitializedWebGPUDevice;
  const limit = 512 * 1024 * 1024; // mapBudget in map-set.hpp.
  const sessions = new Map();
  let next = 0;
  let state;
  function poison(reason) {
    state.error ||= String(reason?.message ?? reason ?? '') || 'Unknown WebGPU error';
  }
  function available() {
    return !!device && module.preinitializedWebGPUDevice === device && !registry.get(device)?.error;
  }
  function init() {
    if (!available()) return 0;
    state = registry.get(device);
    if (!state) {
      state = { used: 0, peak: 0, refused: 0, checking: 0, waiting: 0, retired: 0, error: '' };
      registry.set(device, state);
      // A shared device can outlive an entire Emscripten factory. Bind
      // native operations to the ledger alone so neither persistent
      // callback retains that factory's lexical scope and Wasm heap.
      // Device owners can still collect full diagnostics on their listeners.
      const lost = Object.defineProperty.bind(null, state, 'error', { value: 'Device lost' });
      const uncaptured = Object.defineProperty.bind(null, state, 'error', {
        value: 'Uncaptured WebGPU error',
      });
      device.lost.then(lost, lost);
      device.addEventListener('uncapturederror', uncaptured);
    }
    if (state.error || next === 0x7fffffff) return 0;
    sessions.set(++next, { active: null, pending: null, scratch: null, scopes: 0 });
    return next;
  }
  const filters = ['validation', 'out-of-memory', 'internal'];
  function checkScopes(owner) {
    const promises = [];
    while (owner.scopes) {
      --owner.scopes;
      try {
        promises.push(
          device.popErrorScope().then((error) => {
            if (error) poison(error);
          }, poison),
        );
      } catch (e) {
        poison(e);
      }
    }
    ++state.checking;
    return Promise.all(promises).then(() => {
      --state.checking;
    });
  }
  function retire(ticket) {
    if (!ticket?.bytes || state.error) return;
    // The marker follows *all* draws using this set, including stable frames.
    // Scope callbacks can resolve before or after queue completion.
    ++state.waiting;
    try {
      Promise.all([ticket.checked, device.queue.onSubmittedWorkDone()]).then(() => {
        if (state.error) return;
        state.used -= ticket.bytes;
        --state.waiting;
        ++state.retired;
      }, poison);
    } catch (e) {
      poison(e);
    }
  }
  // For a generation that no frame has used. Once its publication has begun, the queue can still write its textures,
  // so it is retired.
  function drop(ticket) {
    if (ticket?.checked) retire(ticket);
    else state.used -= ticket?.bytes ?? 0;
  }
  function valid(id) {
    return !!sessions.has(id) && !state.error && device === module.preinitializedWebGPUDevice;
  }
  module.mapRetirement = {
    available,
    init,
    valid,
    room: () => limit - state.used,
    reserve(id, bytes) {
      const o = sessions.get(id);
      if (!valid(id) || o.scratch || o.scopes || !Number.isSafeInteger(bytes) || bytes < 0)
        return -1;
      if (bytes > limit - state.used) {
        ++state.refused;
        return 0;
      }
      o.scratch = { bytes };
      state.used += bytes;
      state.peak = Math.max(state.peak, state.used);
      return 1;
    },
    commit(id, ok) {
      const o = sessions.get(id);
      if (ok) {
        drop(o.pending);
        o.pending = o.scratch;
      } else {
        state.used -= o.scratch.bytes;
      }
      o.scratch = null;
    },
    begin(id) {
      if (!valid(id)) return 0;
      const o = sessions.get(id);
      if (!o.pending || o.scopes) return 0;
      if (!o.pending.bytes) return 1;
      try {
        for (const filter of filters) {
          device.pushErrorScope(filter);
          ++o.scopes;
        }
        return 1;
      } catch (error) {
        poison(error);
        checkScopes(o);
        return 0;
      }
    },
    // `submitted` is false for a frame that was abandoned before submission. Its maps are published with the next
    // one. Only errors reported by the browser stop the maps of a device, never an abandoned frame.
    finish(id, submitted) {
      const o = sessions.get(id);
      const ticket = o.pending;
      if (o.scopes) ticket.checked = Promise.all([ticket.checked, checkScopes(o)]);
      if (!submitted) return;
      retire(o.active);
      o.active = ticket.bytes ? ticket : null;
      o.pending = null;
    },
    close(id) {
      const o = sessions.get(id);
      if (!o) return;
      if (o.scopes) {
        poison('Closed during a map submission');
        checkScopes(o);
      }
      if (!state.error) {
        state.used -= o.scratch?.bytes ?? 0;
        drop(o.pending);
        retire(o.active);
      }
      sessions.delete(id);
    },
    report() {
      return { ...state, limit, sessions: sessions.size };
    },
  };
})(Module);
