// SPDX-License-Identifier: MIT
// Runs in the page before its own scripts. `npx raysynapse shot` uses it to hold the clock, look from other places and
// measure the scene. It only asks what the public API answers, and the registry of src/registry.ts finds the renderer.
(() => {
  const registry = (globalThis[Symbol.for('raysynapse')] ??= { renderers: new Set() });
  const request = globalThis.requestAnimationFrame.bind(globalThis), clock = performance.now.bind(performance);
  let steady = false, task = null, held = false, ahead = 0, at = 0, last = 0, armed = false;
  const now = () => (held ? at : clock() + ahead), waiting = new Map();
  Object.defineProperty(performance, 'now', { value: now, configurable: true });
  const turn = () => {
    const jobs = [...waiting.values()], time = now();
    waiting.clear();
    for (const job of jobs) try { job(time); } catch (error) { reportError(error); }
  };
  const arm = () => { if (!armed && !held) armed = true, request(() => { armed = false; if (!held) turn(); if (waiting.size) arm(); }); };
  globalThis.requestAnimationFrame = (job) => { waiting.set(++last, job); arm(); return last; };
  globalThis.cancelAnimationFrame = (id) => { waiting.delete(id); };

  const main = () => [...registry.renderers].filter((one) => !one.disposed && one.canvas.isConnected).sort((a, b) => b.canvas.clientWidth * b.canvas.clientHeight - a.canvas.clientWidth * a.canvas.clientHeight)[0] ?? null;
  const number = (value, digits = 2) => Number(Number(value).toFixed(digits)), list = (values, digits) => [...values].map((value) => number(value, digits));
  const turned = ([x, y, z], q) => { // The point turned by a quaternion.
    const [tx, ty, tz] = [2 * (q.y * z - q.z * y), 2 * (q.z * x - q.x * z), 2 * (q.x * y - q.y * x)];
    return [x + q.w * tx + q.y * tz - q.z * ty, y + q.w * ty + q.z * tx - q.x * tz, z + q.w * tz + q.x * ty - q.y * tx];
  };

  const boxes = new WeakMap(); // The box of each model, in its own space.
  const boxOf = (object) => {
    const { model, position: p, rotation, scale: s } = object;
    if (!boxes.has(model)) boxes.set(model, model.bounds());
    const box = boxes.get(model);
    if (!box) return null;
    const low = [Infinity, Infinity, Infinity], high = [-Infinity, -Infinity, -Infinity];
    for (let corner = 0; corner < 8; ++corner) {
      const point = turned([(corner & 1 ? box.max : box.min)[0] * s.x, (corner & 2 ? box.max : box.min)[1] * s.y, (corner & 4 ? box.max : box.min)[2] * s.z], rotation);
      [p.x, p.y, p.z].forEach((middle, axis) => { low[axis] = Math.min(low[axis], middle + point[axis]); high[axis] = Math.max(high[axis], middle + point[axis]); });
    }
    return { low, high, size: high.map((value, axis) => value - low[axis]), middle: high.map((value, axis) => (value + low[axis]) / 2) };
  };

  /** Size, place and likely problems of every object in the scene. */
  const inspect = () => {
    const renderer = main(), { camera } = renderer, eye = camera.position.toArray(), notes = [];
    const things = renderer.objects.filter((object) => object.visible).map((object) => ({ object, name: object.model.name, box: boxOf(object) })).filter(({ box }) => box);
    const seen = ({ box }) => { // Whether any corner or the middle of the box is in the picture.
      const { low, high, middle } = box;
      if (low.every((value, axis) => value <= eye[axis] && eye[axis] <= high[axis])) return true;
      for (let corner = 0; corner < 9; ++corner) if (renderer.project(corner === 8 ? middle : [corner & 1 ? high[0] : low[0], corner & 2 ? high[1] : low[1], corner & 4 ? high[2] : low[2]])?.inside) return true;
      return false;
    };
    const far = (box) => Math.hypot(...box.middle.map((value, axis) => value - eye[axis]));
    const near = things.map((thing) => ({ ...thing, metres: far(thing.box) })).sort((a, b) => a.metres - b.metres);

    // Gap between each object and the surface below it. Only for objects near the camera, and never for the ground.
    const gaps = new Map(), sunk = new Map(), add = (map, name, entry) => { if (!map.has(name)) map.set(name, []); map.get(name).push(entry); };
    const wide = (box) => Math.max(box.size[0], box.size[2]);
    // Overlapping crowns of two trees on the same ground are intended, unless one trunk is inside the other tree.
    const beside = (a, b) => b && wide(b) < 25 && Math.abs(a.low[1] - b.low[1]) < 0.5 * a.size[1] && Math.hypot(a.middle[0] - b.middle[0], a.middle[2] - b.middle[2]) > 0.15 * wide(b);
    // A ray tests every triangle of the copies that it crosses. The nearest objects come first, for two seconds of real time.
    const loose = near.filter(({ object, box }) => wide(box) <= 25 && object.pickable && object.opacity >= 1), began = clock();
    let checked = 0;
    for (const { object, name, box } of loose) {
      if (clock() - began > 2000) break;
      ++checked;
      const [x, , z] = box.middle, start = box.low[1] + box.size[1] / 2;
      object.pickable = false;
      const down = (y) => renderer.raycast([x, y, z], [0, -1, 0], 500), top = down(box.high[1]);
      // From the centre, to ignore inner surfaces. From the top, to find nearly buried objects: a stone can be half in
      // the ground.
      const buried = top && top.position[1] > box.low[1] + box.size[1] * 0.75 && wide(boxOf(top.object) ?? box) >= 25, hit = buried ? top : down(start);
      object.pickable = true;
      if (!hit) continue;
      const gap = box.low[1] - hit.position[1], entry = { gap: number(gap), at: list(box.middle), above: hit.object.model.name };
      if (gap > Math.max(0.03, object.model.animated ? 0.12 : 0.03)) add(gaps, name, entry);
      else if (gap < -0.35 * box.size[1] && box.size[1] > 0.1 && !beside(box, boxOf(hit.object))) add(sunk, name, { ...entry, gap: number(-gap) });
    }
    const total = new Map();
    for (const { name } of things) total.set(name, (total.get(name) ?? 0) + 1);
    const share = (name, found) => (total.get(name) === 1 ? '' : found.length === total.get(name) ? `, all ${found.length}` : `, ${found.length} of ${total.get(name)}`);
    const worst = (map) => [...map].map(([name, found]) => [name, found.sort((a, b) => b.gap - a.gap)]).sort(([, a], [, b]) => b[0].gap - a[0].gap);
    // A small gap is a mistake. A large one can be intended, as for a sign, a lamp or a bird, so those share one line.
    const [high, low] = [worst(gaps).filter(([, found]) => found[0].gap >= 1), worst(gaps).filter(([, found]) => found[0].gap < 1)];
    for (const [name, found] of low.slice(0, 5)) notes.push(`${name} floats ${found[0].gap} m above ${found[0].above} at [${found[0].at}]${share(name, found)}`);
    if (low.length > 5) notes.push(`${low.length - 5} more models float less than 1 m above something`);
    if (high.length) notes.push(`High in the air, fine for what hangs or flies: ${high.slice(0, 6).map(([name, found]) => `${name} (${number(found[0].gap, 1)} m)`).join(', ')}${high.length > 6 ? ` and ${high.length - 6} more` : ''}`);
    const deep = worst(sunk);
    for (const [name, found] of deep.slice(0, 5)) notes.push(`${name} is ${found[0].gap} m deep in ${found[0].above} at [${found[0].at}]${share(name, found)}`);
    if (deep.length > 5) notes.push(`${deep.length - 5} more models are deep in something`);
    if (checked < loose.length) notes.push(`Only the ${checked} nearest of ${loose.length} objects were checked for gaps, which took 2 s. Move the camera to check others`);

    // Coplanar top faces flicker. In the order of their low x, each surface meets only the next ones that begin before it ends.
    const flat = things.filter(({ box }) => box.size[1] < 0.5 && wide(box) > 1).sort((a, b) => a.box.low[0] - b.box.low[0]), fights = new Set();
    for (let i = 0; i < flat.length && fights.size < 3; ++i) for (let j = i + 1; j < flat.length && fights.size < 3 && flat[j].box.low[0] < flat[i].box.high[0]; ++j) {
      const [a, b] = [flat[i].box, flat[j].box], over = [0, 2].map((axis) => Math.min(a.high[axis], b.high[axis]) - Math.max(a.low[axis], b.low[axis]));
      if (Math.abs(a.high[1] - b.high[1]) < 0.0015 && over[0] > 0.2 && over[1] > 0.2) fights.add(`${flat[i].name} and ${flat[j].name} have their tops at the same height, ${number(a.high[1], 3)} m, and will flicker. Move one by 0.01 m`);
    }
    notes.push(...fights);

    const places = new Map();
    for (const { object, name, box } of things) {
      const key = `${name}@${list(box.low, 3)},${list(box.high, 3)}`;
      places.set(key, (places.get(key) ?? 0) + 1);
      if (object.model.animated && (box.size[1] < 0.2 || box.size[1] > 12)) notes.push(`${name} is ${number(box.size[1], 3)} m tall. A person is about 1.75 m. Set its scale`);
      if (!box.middle.every(Number.isFinite)) notes.push(`${name} has a place that is not a number`);
    }
    for (const [key, count] of places) if (count > 1) notes.push(`${count} copies of ${key.split('@')[0]} are in the same place`);

    const inView = near.filter(seen), inside = near.find(({ object, box }) => object.pickable && !object.model.animated && wide(box) < 25 && box.low.every((value, axis) => value < eye[axis] && eye[axis] < box.high[axis]));
    if (!things.length) notes.push('The scene is empty');
    else if (!inView.length) notes.push(`Nothing is in the picture. The camera is at [${list(eye)}] and looks along [${list(camera.direction)}]. The nearest thing is ${near[0].name} at [${list(near[0].box.middle)}]`);
    if (inside && !renderer.raycast(eye, camera.direction.map((value) => -value), wide(inside.box))) notes.push(`The camera may be inside ${inside.name}`);
    for (const model of new Set(things.map(({ object }) => object.model))) for (const note of model.notes) notes.push(`${model.name}: ${note}`);

    const groups = new Map();
    for (const { object, name, box, metres } of near) {
      const group = groups.get(name) ?? { name, copies: 0, size: list(box.size), at: list(box.middle), metres: number(metres, 1), clip: object.clip ?? undefined, clips: object.model.clips.length ? object.model.clips.map((clip) => clip.name) : undefined };
      ++group.copies;
      groups.set(name, group);
    }
    const { scene, lights, temporal, quality, width, height, exposure } = renderer.stats, { lighting, effects } = renderer;
    return {
      quality, size: [width, height], camera: { position: list(eye), target: list(camera.target.toArray()), direction: list(camera.direction), fov: number(camera.fov, 3) },
      sun: { direction: list(lighting.direction), radiance: list(lighting.radiance) }, fog: number(effects.fog.extinction, 4), exposure: exposure ?? undefined,
      copies: things.length, inView: inView.length, models: [...groups.values()], stats: scene, lights, temporal: temporal?.technique, notes: notes.length > 25 ? [...notes.slice(0, 24), `${notes.length - 24} more notes were left out`] : notes,
    };
  };

  /** Camera position for a named view of the current target. */
  const stand = (view) => {
    const renderer = main(), { camera } = renderer, eye = camera.position.toArray();
    if (typeof view === 'object') return { position: view.position, target: view.target ?? [0, 1, 0], fov: view.fov ?? camera.fov };
    const hit = renderer.raycast(eye, camera.direction, 200), away = Math.min(60, Math.max(3, hit?.distance ?? Math.hypot(...camera.target.toArray().map((value, axis) => value - eye[axis]))));
    const middle = eye.map((value, axis) => value + camera.direction[axis] * away), heading = Math.atan2(-camera.direction[0], -camera.direction[2]);
    const boxed = renderer.objects.filter((object) => object.visible).map(boxOf).filter((box) => box && Math.max(box.size[0], box.size[2]) < 25 && Math.hypot(box.middle[0] - middle[0], box.middle[2] - middle[2]) < 12);
    const reach = Math.min(14, Math.max(3, ...boxed.map((box) => Math.hypot(box.middle[0] - middle[0], box.middle[2] - middle[2]) + Math.max(box.size[0], box.size[2]) / 2)));
    if (view === 'top') return { position: [middle[0], middle[1] + reach * 2.2, middle[2]], target: middle, up: [-Math.sin(heading), 0, -Math.cos(heading)], fov: 0.8 };
    const turn = { front: 0, right: Math.PI / 2, back: Math.PI, left: -Math.PI / 2, corner: Math.PI / 4 }[view], way = heading + turn, high = view === 'corner' ? 0.62 : 0.3, out = reach * 1.6;
    return { position: [middle[0] + Math.sin(way) * out * Math.cos(high), middle[1] + out * Math.sin(high), middle[2] + Math.cos(way) * out * Math.cos(high)], target: middle, fov: 0.8 };
  };

  globalThis.__raysynapse = {
    renderer: main,
    // Something that may wait for frames, such as a new sky. The clock stands still, so the caller plays on until it has settled.
    begin(run) { task = null; void (async () => { try { task = { value: await run(main()) }; } catch (error) { task = { error: String(error?.message ?? error) }; } })(); },
    settled: () => task && { ...task, value: JSON.parse(JSON.stringify(task.value ?? null)) },
    views: ['top', 'front', 'back', 'left', 'right', 'corner'],
    /** `level` is what --quality asks for, else null. */
    state: (level) => {
      const renderer = main();
      if (renderer && !steady) steady = true, renderer._inside.steady(level);
      return { canvas: !!document.querySelector('canvas'), renderer: !!renderer, busy: renderer ? renderer._inside.busy() : true, begun: !!renderer?._inside.begun(), text: document.body?.innerText.trim().slice(0, 400) ?? '' };
    },
    /** From here on time advances only with `step`. */
    hold() { if (!held) { at = now(); held = true; } },
    /**
     * Play this many frames, `seconds` apart, as fast as the graphics card can. The game runs in each one. Every sixth is drawn, and the
     * last `full`, which a picture is made of. Answers with the milliseconds and the number of the drawn ones.
     */
    async step(count, seconds, full = 24) {
      const renderer = main(), device = renderer?.device, start = clock();
      let drawn = 0;
      try {
        for (let i = 0; i < count; ++i) {
          const draw = i % 6 === 0 || i >= count - full;
          renderer?._inside.rest(!draw);
          drawn += draw;
          at += seconds * 1000;
          turn();
          await device?.queue.onSubmittedWorkDone();
          if (!waiting.size) break; // Nothing draws by itself.
        }
      } finally { renderer?._inside.rest(false); }
      return { ms: clock() - start, drawn, draws: waiting.size > 0 };
    },
    look(view) { main()._inside.look(view ? stand(view) : null); },
    inspect,
    pick(x, y) {
      const hit = main().pick({ clientX: x, clientY: y });
      return hit ? { name: hit.object.model.name, metres: number(hit.distance), at: list(hit.position), normal: list(hit.normal), part: hit.part } : null;
    },
    /** The names of what the picture shows, with a place on the page for each. */
    labels() {
      const renderer = main(), taken = [], found = [];
      for (const object of renderer.objects) {
        const box = object.visible && boxOf(object), spot = box && renderer.project(box.middle);
        if (!spot?.inside || Math.max(...box.size) > 40) continue;
        const hit = renderer.pick({ clientX: spot.x + renderer.canvas.getBoundingClientRect().left, clientY: spot.y + renderer.canvas.getBoundingClientRect().top });
        if (hit && hit.object !== object) continue;
        if (taken.some(([x, y]) => Math.abs(x - spot.x) < 90 && Math.abs(y - spot.y) < 16)) continue;
        taken.push([spot.x, spot.y]);
        found.push({ name: object.model.name, x: Math.round(spot.x), y: Math.round(spot.y), at: list(box.middle, 1) });
        if (found.length >= 40) break;
      }
      return found;
    },
    async profile(milliseconds) {
      // Return to real time, because the page draws in its own loop here.
      const { profiler } = main();
      ahead = now() - clock();
      held = false;
      arm();
      await new Promise((done) => setTimeout(done, 300));
      profiler.start();
      await new Promise((done) => setTimeout(done, milliseconds));
      const report = profiler.report();
      profiler.stop();
      at = now();
      held = true;
      return report;
    },
  };
})();
