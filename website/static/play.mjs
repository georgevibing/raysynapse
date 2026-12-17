import {createWorld} from "./worlds/render.mjs";

export async function play(id, signal, failed) {
  const modal = document.querySelector("#flight");
  const $ = selector => modal.querySelector(selector);
  const c = $("canvas"), fly = $("#fly"), time = $("input"), pause = $("#pause");
  const scene = await createWorld(c, id, failed, signal);
  if (signal.aborted) { scene.close(); return; }
  const listen = (element, event, callback) => element.addEventListener(event, callback, {signal});
  const keys = new Set();
  const reduced = matchMedia("(prefers-reduced-motion: reduce)");
  let touch = matchMedia("(pointer:coarse)").matches;
  let free = false, paused = reduced.matches;
  listen(reduced, "change", () => {
    if (reduced.matches) { paused = true; sync(); }
  });
  let pose, yaw, pitch, drag, t = 0, last = 0, handle, dirty = true, released = false;
  const resize = () => {
    // Spend more pixels on a still inspection. The fjord's coast trace is
    // the most expensive pass while moving, so cap it separately.
    const still = paused && !free;
    const pixels = still ? 2560 * 1440 : id === "meridian" ? 1280 * 720 : 1440000;
    const scale = Math.min(devicePixelRatio, (still ? 2560 : 1920) / c.clientWidth,
      (still ? 1440 : 1080) / c.clientHeight, Math.sqrt(pixels / (c.clientHeight * c.clientWidth)));
    const width = Math.max(1, Math.round(c.clientWidth * scale));
    const height = Math.max(1, Math.round(c.clientHeight * scale));
    if (width === c.width && height === c.height) return;
    c.width = width;
    c.height = height;
    dirty = true;
  };
  resize();
  const observer = new ResizeObserver(resize);
  observer.observe(c);
  signal.addEventListener("abort", () => {
    cancelAnimationFrame(handle);
    observer.disconnect();
    scene.close();
  }, {once: true});
  // Jump from the rail to a beat without waiting for the whole loop.
  const [stamp, eventName] = {
    heliopause: [8.6, "Eclipse"],
    choir: [9.7, "Orrery"],
    meridian: [8.35, "Breach"]
  }[id];
  const cue = $("#moment");
  cue.style.setProperty("--cue", 100*stamp/18+"%");
  cue.querySelector("span").textContent = eventName + " · " + stamp + " s";
  cue.setAttribute("aria-label","Pause at " + eventName + ", " + stamp + " seconds");
  listen(cue, "click", () => {
    paused = true;
    t = stamp;
    if (free) toggle();
    c.focus();
    sync();
  });

  // Let the image fill the screen. A pointer move or key always restores
  // the controls. Keep the HUD for scrubbing, keyboard focus and touch.
  let timer;
  function reveal() {
    clearTimeout(timer);
    modal.classList.remove("idle");
    if (!touch && !paused && !free && !modal.classList.contains("immersive")) {
      timer = setTimeout(() => {
        if (document.activeElement === c && !$(".hud").matches(":hover")) modal.classList.add("idle");
      }, 3250);
    }
  }
  signal.addEventListener("abort", () => {
    clearTimeout(timer);
    modal.classList.remove("idle", "immersive");
  }, {once:true});
  listen(modal, "pointermove", reveal);
  listen(modal, "focusin", reveal);
  listen(c, "click", () => { modal.classList.remove("immersive"); reveal(); });
  function sync() {
    resize();
    reveal();
    fly.textContent = free ? "Guided flight" : "Fly freely";
    pause.classList.toggle("paused", paused);
    pause.setAttribute("aria-label", paused ? "Play animation" : "Pause animation");
    $("#hint").textContent = free
      ? (touch ? "Drag to look · Arrows to move" : "Mouse to look · WASD to move · Q / E for height")
      : (touch ? "Guided flight" : "Space to pause · Backtick to fly · H to hide controls");
    $(".touch").hidden = !touch || !free;
    dirty = true;
  }
  function toggle() {
    free = !free;
    if (free) {
      released = false;
      pose = scene.camera(t, c.width / c.height);
      const [x,y,z] = pose.target.map((v,i) => v - pose.eye[i]);
      yaw = Math.atan2(x, -z);
      pitch = Math.atan2(y, Math.hypot(x,z));
      if (!touch) c.requestPointerLock?.()?.catch(() => {});
    } else if (document.pointerLockElement === c) document.exitPointerLock();
    keys.clear();
    sync();
    c.focus();
  }
  function reset() {
    t = 0;
    if (free) toggle();
    sync();
  }
  function togglePause() { paused = !paused; sync(); }
  listen(fly, "pointerdown", e => { touch = e.pointerType === "touch"; });
  listen(fly, "click", toggle);
  listen(pause, "click", () => { togglePause(); c.focus(); });
  listen($("#reset"), "click", () => { reset(); c.focus(); });
  listen(time, "input", () => { paused = true; t = +time.value; sync(); });
  $("#full").hidden = !document.fullscreenEnabled;
  listen($("#full"), "click", async () => {
    try {
      if (document.fullscreenElement) await document.exitFullscreen();
      else await document.documentElement.requestFullscreen();
    } catch { $("#full").hidden = true; }
  });
  listen(document, "keydown", e => {
    if (e.metaKey || e.ctrlKey || e.altKey || e.repeat) return;
    if (e.code === "KeyH") {
      modal.classList.toggle("immersive");
      c.focus();
    } else if (e.code === "Tab") modal.classList.remove("immersive");
    reveal();
    if (e.code === "Backquote") { touch = false; toggle(); }
    else if (e.code === "KeyR") reset();
    else if (e.code === "Space" && e.target.tagName !== "BUTTON") { e.preventDefault(); togglePause(); }
    else keys.add(e.code);
  });
  listen(document, "keyup", e => keys.delete(e.code));
  listen(window, "blur", () => keys.clear());
  listen(document, "pointerlockchange", () => {
    released = document.pointerLockElement !== c;
    if (free && released) $("#hint").textContent = "Click the view to resume mouse look";
    else sync();
  });
  for (const button of modal.querySelectorAll("[data-key]")) {
    listen(button, "pointerdown", e => { button.setPointerCapture(e.pointerId); keys.add(button.dataset.key); });
    listen(button, "lostpointercapture", () => keys.delete(button.dataset.key));
  }
  listen(c, "pointerdown", e => {
    if (!free) return;
    if (e.pointerType === "touch") {
      touch = true;
      released = false;
      sync();
      drag = [e.clientX, e.clientY]; c.setPointerCapture(e.pointerId);
    } else if (!document.pointerLockElement) {
      touch = false;
      released = false;
      sync();
      c.requestPointerLock?.()?.catch(() => {});
    }
  });
  listen(c, "lostpointercapture", () => drag = null);
  listen(c, "pointermove", e => {
    if (!free || released) return;
    let dx = e.movementX, dy = e.movementY;
    if (e.pointerType === "touch") {
      if (!drag) return;
      dx = (e.clientX - drag[0]) * 2;
      dy = (e.clientY - drag[1]) * 2;
      drag = [e.clientX,e.clientY];
    }
    yaw += dx * .0024;
    pitch = Math.max(-1.54, Math.min(1.54, pitch - dy * .0024));
    dirty = true;
  });
  function move(dt) {
    const dir = [Math.sin(yaw)*Math.cos(pitch), Math.sin(pitch), -Math.cos(yaw)*Math.cos(pitch)];
    const speed = pose.speed * dt * (keys.has("ShiftLeft") || keys.has("ShiftRight") ? 3 : 1);
    const axis = (plus, minus) => Number(keys.has(plus)) - Number(keys.has(minus));
    const side = [Math.cos(yaw), 0, Math.sin(yaw)];
    pose.eye = pose.eye.map((v,i) => v + speed * (dir[i] * axis("KeyW","KeyS") +
      side[i] * axis("KeyD","KeyA") + (i === 1 ? axis("KeyE","KeyQ") : 0)));
    pose.target = pose.eye.map((v,i) => v + dir[i]);
    return pose;
  }
  function frame(now) {
    if (signal.aborted) return;
    const dt = last ? Math.min(.08, (now-last)/1000) : 0;
    last = now;
    if (!paused) t = (t + dt) % 18;
    if (dirty || !paused || (free && keys.size)) {
      try { scene.draw(t, free ? move(dt) : undefined); }
      catch (error) { failed(error); return; }
      time.value = t;
      dirty = false;
    }
    handle = requestAnimationFrame(frame);
  }
  $("#status").textContent = "";
  $(".hud").hidden = false;
  c.style.visibility = "visible";
  c.focus();
  sync();
  handle = requestAnimationFrame(frame);
}
