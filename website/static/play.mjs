import {createWorld} from "./worlds/render.mjs";

export async function play(id, signal, failed) {
  const modal = document.querySelector("#flight");
  const $ = selector => modal.querySelector(selector);
  const c = $("canvas"), fly = $("#fly"), time = $("input"), pause = $("#pause");
  const scene = await createWorld(c, id, failed, signal);
  if (signal.aborted) { scene.close(); return; }
  const listen = (element, event, callback) => element.addEventListener(event, callback, {signal});
  const keys = new Set();
  const touch = matchMedia("(pointer:coarse)").matches;
  let free = false, paused = matchMedia("(prefers-reduced-motion: reduce)").matches;
  let pose, yaw, pitch, drag, t = 0, last = 0, handle, dirty = true, released = false;
  const resize = () => {
    const scale = Math.min(devicePixelRatio, 1920 / c.clientWidth, 1080 / c.clientHeight,
      Math.sqrt(1440000 / (c.clientHeight * c.clientWidth)));
    c.width = Math.max(1, Math.round(c.clientWidth * scale));
    c.height = Math.max(1, Math.round(c.clientHeight * scale));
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
  function sync() {
    fly.textContent = free ? "Guided flight" : "Fly freely";
    pause.classList.toggle("paused", paused);
    pause.setAttribute("aria-label", paused ? "Play animation" : "Pause animation");
    $("#hint").textContent = free
      ? (touch ? "Drag to look · Arrows to move" : "Mouse to look · WASD to move · Q / E for height")
      : (touch ? "Guided flight" : "Space to pause · Backtick to fly · R to reset");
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
    if (e.code === "Backquote") toggle();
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
      drag = [e.clientX, e.clientY]; c.setPointerCapture(e.pointerId);
    } else if (!document.pointerLockElement) {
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
