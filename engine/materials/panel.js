// Optional Wasm adapter. The editor owns validation, history and the control descriptors.
window.MaterialPanel = (() => {
  const styles = `
    :host {display:block;width:min(410px,100%);color-scheme:dark;--muted:#a8b6c8;
      --edge:#354355;--ink:#eff5fa;--accent:#94e7cf;--surface:#17202d;color:var(--ink);
      background:var(--surface);border:1px solid var(--edge);border-radius:16px;
      box-shadow:0 12px 32px #0003;font:14px/1.35 system-ui,sans-serif}
    * {box-sizing:border-box}
    header {padding:16px 18px 12px;display:grid;gap:12px}
    .name,.actions,.dock,.line {display:flex;align-items:center;gap:8px;flex-wrap:wrap}
    .name {justify-content:space-between}
    h2 {margin:0;font:600 19px/1.2 system-ui,sans-serif;letter-spacing:-.4px}
    small {color:var(--muted);font-size:12px}
    button,select,input[type=number] {appearance:auto;background:#202e40;border:1px solid #46556b;
      border-radius:7px;min-height:32px;color:inherit;font:inherit;min-width:0;padding:5px 8px}
    button,select,summary,input[type=range],input[type=color] {cursor:pointer}
    button:hover:enabled,select:hover:enabled {border-color:var(--accent)}
    button:disabled,select:disabled,input:disabled,fieldset:disabled {opacity:.5;cursor:default}
    button[aria-pressed=true],.primary {background:var(--accent);border-color:var(--accent);color:#08241f}
    :focus-visible {outline:2px solid var(--accent);outline-offset:3px}
    .actions button,.dock button {font-size:13px;font-weight:550;flex:1}
    .actions button:nth-child(3){flex:1.75}
    .line > select{flex:1}
    input[type=color] {width:40px;height:34px;background:transparent;border:0;padding:0}
    input[type=range],input[type=checkbox] {margin:0;accent-color:var(--accent);min-width:0}
    input[type=number]{font-variant-numeric:tabular-nums;width:100%;text-align:right;padding-right:2px}
    input[type=checkbox]{width:18px;height:18px;justify-self:end}
    fieldset {margin:0;border:0;padding:0;min-width:0}
    details{padding:0 18px;border-top:1px solid var(--edge)}
    details[open]{padding-bottom:13px}
    summary{color:#d7e3ed;font-weight:600;padding:12px 0}
    .row {display:grid;grid-template-columns: minmax(88px,1fr) minmax(70px,1fr) 78px;
      gap:10px;align-items:center;min-height:38px;font-size:13px}
    .row.short {grid-template-columns:minmax(125px,1fr) 1fr}
    .row > span {color:#bfcddc}
    .row:has(:disabled) > span {color:#8e9ba8}
    footer {padding:14px 18px;border-top:1px solid var(--edge)}
    output {display:block;min-height:18px;font-size:12px;color:var(--muted);margin:10px 0 0}
    output.alert{color:#ffc19d}
    @media(max-width:390px){.row{grid-template-columns:minmax(70px,1fr) minmax(50px,1fr) 67px;gap:6px}}
  `;

  function mount(host, module, redraw) {
    const encoder = new TextEncoder();
    const send = (command) => {
      const bytes = encoder.encode(JSON.stringify(command));
      const address = module._materialInput(bytes.byteLength);
      if (!address) throw new Error('Editor unavailable or import too large.');
      module.HEAPU8.set(bytes, address);
      const response = JSON.parse(module.ccall('materialAction', 'string', [], []));
      if (response.error) throw new Error(response.error);
      return response;
    };
    const schema = send({ op: 'attach' });
    let state = schema;
    let disposed = false;
    const container = document.createElement('aside');
    container.setAttribute('data-material-editor', '');
    container.setAttribute('aria-label', 'Material authoring');
    const shadow = container.attachShadow({ mode: 'open' });
    const add = (tag, parent, text, cls) => {
      const control = document.createElement(tag);
      if (text) control.textContent = text;
      if (cls) control.className = cls;
      parent.append(control);
      return control;
    };
    add('style', shadow, styles);
    const header = add('header', shadow);
    const title = add('div', header, null, 'name');
    add('h2', title, 'Materials');
    const badge = add('small', title);
    const line = add('div', header, null, 'line');
    const picker = add('input', line);
    picker.type = 'color';
    picker.setAttribute('aria-label', 'sRGB base colour');
    picker.title = 'Choose a colour in sRGB. Sliders show linear factors.';
    const slots = add('select', line);
    slots.setAttribute('aria-label', 'Material');
    for (const [i, name] of schema.slots.entries()) slots.add(new Option(name, String(i)));
    slots.onchange = () => run({ op: 'select', slot: Number(slots.value) }, false);
    const actions = add('div', header, null, 'actions');
    const button = (parent, name, click) => {
      const node = add('button', parent, name);
      node.type = 'button';
      node.onclick = click;
      return node;
    };
    const action = (name, op) => button(actions, name, () => run({ op }));
    const undo = action('Undo', 'undo');
    const redo = action('Redo', 'redo');
    const compare = action('Show original', 'compare');
    const restore = action('Restore', 'restore');
    restore.title = 'Restore this material';
    const form = add('fieldset', shadow);
    const footer = add('footer', shadow);
    const dock = add('div', footer, null, 'dock');
    const message = add('output', footer);
    message.setAttribute('aria-live', 'polite');
    const notify = (text, failure = false) => {
      message.textContent = text;
      message.classList.toggle('alert', failure);
    };
    let frame;
    function draw() {
      if (frame) return;
      frame = requestAnimationFrame(async () => {
        frame = null;
        try {
          await redraw();
        } catch (error) {
          notify(error.message, true);
        }
      });
    }
    function run(command, repaint = true) {
      if (disposed) return;
      try {
        state = send(command);
        sync();
        if (repaint) draw();
        notify('Edits stay in memory until you export a library.');
        return state;
      } catch (error) {
        sync();
        notify(error.message, true);
      }
    }

    const listeners = new AbortController();
    const watch = (target, type, fn) =>
      target.addEventListener(type, fn, { signal: listeners.signal });
    let dragging = false;
    function begin(event) {
      if (event.button !== 0 || dragging) return;
      dragging = true;
      run({ op: 'begin' }, false);
    }
    function end() {
      if (!dragging) return;
      dragging = false;
      run({ op: 'end' }, false);
    }
    for (const event of ['pointerup', 'pointercancel', 'blur']) watch(window, event, end);
    watch(shadow, 'keydown', (event) => {
      event.stopPropagation();
      if (event.target.type === 'number' || !(event.ctrlKey || event.metaKey)) return;
      const key = event.key.toLowerCase();
      if (key !== 'z' && key !== 'y') return;
      event.preventDefault();
      (key === 'y' || event.shiftKey ? redo : undo).click();
    });
    function set(field, value) {
      const { id, component } = field;
      if (component >= 0) {
        const vector = state.values[id].slice();
        vector[component] = value;
        value = vector;
      }
      run({ op: 'set', patch: { [id]: value } });
    }
    // A native picker emits many input events while open. Commit its final colour once.
    picker.onchange = () => {
      const rgb = picker.value
        .slice(1)
        .match(/../g)
        .map((hex) => {
          const c = Number.parseInt(hex, 16) / 255;
          return c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
        });
      run({ op: 'set', patch: { base: [...rgb, state.values.base[3]] } });
    };

    const groups = new Map();
    const controls = schema.fields.map((field) => {
      const { group, label, type, id, component } = field;
      if (!groups.has(group)) {
        const section = add('details', form);
        section.open = groups.size < 2;
        add('summary', section, group);
        groups.set(group, section);
      }
      const row = add('div', groups.get(group), null, 'row');
      add('span', row, label);
      if (type !== 'number') {
        row.classList.add('short');
        const select = type === 'choice';
        const widget = add(select ? 'select' : 'input', row);
        widget.setAttribute('aria-label', label);
        if (select) {
          for (const option of field.options) widget.add(new Option(option || 'None', option));
        } else widget.type = 'checkbox';
        widget.disabled = !!field.locked;
        if (field.locked) widget.title = 'This host keeps GPU bindings fixed.';
        widget.onchange = () => set(field, select ? widget.value : widget.checked);
        return (values) => {
          if (select) widget.value = values[id];
          else widget.checked = values[id];
        };
      }
      const slider = add('input', row);
      const number = add('input', row);
      const exponential = field.max > 100;
      slider.type = 'range';
      number.type = 'number';
      for (const input of [slider, number]) {
        input.min = field.min;
        input.max = Number(field.max.toPrecision(7));
        input.step = Number(field.step.toPrecision(7));
      }
      if (exponential) Object.assign(slider, { min: 0, max: 1, step: 0.001 });
      number.setAttribute('aria-label', `${label} value`);
      slider.setAttribute('aria-label', label);
      number.onchange = () => {
        if (Number.isFinite(number.valueAsNumber)) set(field, number.valueAsNumber);
        else sync();
      };
      number.onkeydown = (ev) => {
        if (ev.key === 'Enter') number.blur();
      };
      slider.onpointerdown = begin;
      slider.oninput = () => {
        const t = slider.valueAsNumber;
        set(field, exponential ? Math.min(field.max, Math.expm1(t * Math.log1p(field.max))) : t);
      };
      return (values) => {
        const value = component >= 0 ? values[id][component] : values[id];
        slider.value = exponential ? Math.log1p(value) / Math.log1p(field.max) : value;
        slider.setAttribute('aria-valuetext', String(Number(value.toPrecision(4))));
        number.value = String(Number(value.toPrecision(6)));
        const locked =
          (id === 'normalScale' && !values.normal) ||
          (id === 'rotation' && !values.anisotropy) ||
          (['attenuationColour', 'attenuationDistance'].includes(id) && !values.transmission) ||
          (id === 'thickness' && !values.transmission && !values.scatter) ||
          (id === 'scatterDistance' && !values.scatter) ||
          (['irisCentre', 'irisDepth', 'corneaShape', 'pupilPainted', 'pupil', 'limbus'].includes(id) && !values.iris) ||
          (['hairAcross', 'hairTilt', 'hairRotation'].includes(id) && !values.hair) ||
          (id === 'sheenRoughness' && !values.sheenColour.some(Boolean)) ||
          (id === 'cutoff' && values.alpha !== 'mask');
        number.disabled = slider.disabled = locked;
      };
    });

    const input = add('input', footer);
    input.type = 'file';
    input.accept = 'application/json,.json';
    input.hidden = true;
    input.setAttribute('aria-label', 'Material library file');
    const reset = button(dock, 'Reset all', () => run({ op: 'reset' }));
    const load = button(dock, 'Import', () => input.click());
    input.onchange = async () => {
      const file = input.files[0];
      input.value = '';
      if (!file) return;
      try {
        if (file.size > schema.maxBytes) throw new Error('Choose a JSON file of at most 1 MiB.');
        const text = new TextDecoder('utf-8', { fatal: true }).decode(await file.arrayBuffer());
        if (run({ op: 'load', text }))
          notify('Library loaded. Undo to return to the previous setup.');
      } catch (error) {
        notify(error.message, true);
      }
    };
    const save = button(dock, 'Export JSON', () => {
      const response = run({ op: 'export' }, false);
      if (!response) return;
      const url = URL.createObjectURL(new Blob([response.text], { type: 'application/json' }));
      const anchor = document.createElement('a');
      anchor.download = `${schema.scope}.materials.json`;
      anchor.href = url;
      anchor.click();
      setTimeout(() => URL.revokeObjectURL(url), 1000);
      notify('Library exported. Import it to restore these surfaces.');
    });
    save.className = 'primary';
    function sync() {
      const original = state.compare;
      undo.disabled = !state.undo;
      redo.disabled = !state.redo;
      restore.disabled = original || !state.edited;
      compare.textContent = original ? 'Show edits' : 'Show original';
      compare.setAttribute('aria-pressed', String(original));
      for (const node of [form, reset, save, load, picker]) node.disabled = original;
      badge.textContent = original ? 'Original' : state.edited ? 'Edited' : 'Source';
      slots.value = String(state.slot);
      const hex = state.values.base.slice(0, 3).map((v) => {
        const c = v <= 0.0031308 ? 12.92 * v : 1.055 * v ** (1 / 2.4) - 0.055;
        return Math.round(255 * c)
          .toString(16)
          .padStart(2, '0');
      });
      picker.value = `#${hex.join('')}`;
      for (const refresh of controls) refresh(state.values);
    }
    sync();
    notify('Edits stay in memory until you export a library.');
    host.append(container);
    return {
      dispose() {
        if (disposed) return;
        end();
        if (state.compare) run({ op: 'compare' });
        send({ op: 'detach' });
        disposed = true;
        listeners.abort();
        container.remove();
      },
    };
  }
  return { mount };
})();
