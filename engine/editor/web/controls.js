// Browser adapter for the editor descriptor. Hosts supply their own layout and
// callbacks. No renderer, Wasm, storage or game instance lives in a widget.
window.RenderControls = (() => {
  let nextId = 0;
  const newId = () => `render-control-${++nextId}`;

  // Avoid exposing binary float rounding from a C++ descriptor in HTML steps.
  const decimal = (n) => String(Number(n.toPrecision(7)));
  function range(container, { label, min, max, step = 0.01 }, change, beginDrag) {
    const row = document.createElement('div');
    row.className = 'range';
    const caption = document.createElement('label');
    const slider = document.createElement('input');
    const number = document.createElement('input');
    slider.type = 'range';
    number.type = 'number';
    for (const input of [slider, number]) {
      input.min = decimal(min);
      input.max = decimal(max);
      input.step = decimal(step);
    }
    caption.htmlFor = slider.id = newId();
    caption.textContent = label;
    number.setAttribute('aria-label', `${label} value`);
    const sync = (value) => {
      slider.value = value;
      number.value = slider.value;
    };
    slider.oninput = () => {
      sync(slider.valueAsNumber);
      change(slider.valueAsNumber);
    };
    slider.onpointerdown = (event) => {
      if (event.button === 0) beginDrag?.();
    };
    number.onchange = () => {
      if (Number.isFinite(number.valueAsNumber)) {
        slider.value = number.value;
        slider.oninput();
      } else sync(slider.valueAsNumber);
    };
    number.onkeydown = (event) => {
      if (event.key === 'Enter') number.blur();
    };
    row.append(caption, slider, number);
    container.append(row);
    return sync;
  }

  function mount(schema, containers, edits) {
    // Keep host headings and pre-existing controls intact across scene swaps.
    const nodes = [];
    const groups = {};
    for (const key of Object.keys(containers)) groups[key] = document.createDocumentFragment();
    // A drag counts once, even if the pointer leaves the panel.
    let dragging = false;
    const events = ['pointerup', 'pointercancel', 'blur'];
    function endDrag() {
      if (!dragging) return;
      dragging = false;
      for (const event of events) window.removeEventListener(event, endDrag);
      edits.end();
    }
    function beginDrag() {
      endDrag();
      edits.begin();
      dragging = true;
      for (const event of events) window.addEventListener(event, endDrag);
    }
    const settings = (groups.settings ? schema.settings : []).map((field, i) => {
      const set = range(groups.settings, field, (v) => edits.setting(i, v), beginDrag);
      return (look) => set(look.settings[field.id]);
    });
    const lights = (groups.lights ? schema.lights : []).map(({ id, label, softness }, i) => {
      const row = document.createElement('div');
      row.className = 'source';
      const toggle = document.createElement('input');
      toggle.type = 'checkbox';
      toggle.setAttribute('aria-label', label);
      row.append(toggle);
      let radius = 1;
      function change(value) {
        radius = value;
        edits.light(i, toggle.checked, value);
      }
      let set;
      if (softness) {
        set = range(row, { ...schema.softness, label }, change, beginDrag);
        row.querySelector('input[type=range]').setAttribute('aria-label', `${label} softness`);
      } else {
        const caption = document.createElement('label');
        caption.htmlFor = toggle.id = newId();
        caption.textContent = label;
        row.append(caption);
      }
      toggle.oninput = () => change(radius);
      groups.lights.append(row);
      return (look) => {
        const value = look.lights[id];
        toggle.checked = value.enabled;
        radius = value.softness ?? 1;
        set?.(radius);
      };
    });
    const factors = schema.factors.map((field, i) => {
      const group = field.colour ? (groups.colour ?? groups.factors) : groups.factors;
      if (!group) return null;
      return range(group, field, (v) => edits.factor(i, v), beginDrag);
    });
    for (const [key, group] of Object.entries(groups)) {
      nodes.push(...group.children);
      containers[key].append(group);
    }
    return {
      endDrag,
      refresh(look) {
        for (const sync of settings) sync(look);
        for (const sync of lights) sync(look);
      },
      refreshMaterial(read) {
        factors.forEach((set, i) => {
          set?.(read(i));
        });
      },
      dispose() {
        endDrag();
        for (const node of nodes) node.remove();
      },
    };
  }

  // Scope slots even when two games or rooms share a development origin.
  function slotKey({ project, scene }, slot) {
    return ['render.look.v2', project, scene, slot].map(encodeURIComponent).join(':');
  }
  return { range, mount, slotKey };
})();
