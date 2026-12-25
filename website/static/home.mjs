// Text and pictures below the first screen wait for this class before they hide and arrive.
// If this script never runs, everything is simply there.
document.documentElement.classList.add("js");
const $ = selector => document.querySelector(selector);
const worlds = ["choir", "heliopause", "meridian"];
const names = ["The Drowned Choir", "Heliopause", "Blue Meridian"];
// Scenes that open by their address alone.
const guests = {flats: "Salt Flats"};
const buttons = [...document.querySelectorAll(".thumb")];
const backgrounds = document.querySelectorAll(".back");
const menu = $(".menu"), film = $("#film"), flight = $("#flight"), video = $("#film video");
let current = 0;
const hero = $(".hero"), landscape = $(".landscape"), motion = $("#motion");
const reduced = matchMedia("(prefers-reduced-motion: reduce)");
const previews = new Map();
const fine = matchMedia("(hover: hover) and (pointer: fine)");
let playing = false, inView = true, auto, chosen = false, overScene = false;
// The worlds take turns until the visitor picks one. The turn waits while the page is busy elsewhere.
function hold() {
  hero.classList.toggle("held", playing || overScene || !inView || document.hidden || film.open || flight.open || hero.matches(":focus-within"));
}
function endTour() { hero.classList.remove("touring"); }
function updateMotion() {
  const name = (playing ? "Pause" : "Play") + " scene preview";
  motion.title = name;
  motion.setAttribute("aria-label", name);
  motion.classList.toggle("running", playing);
  hold();
  const visible = playing && inView && !document.hidden && !film.open && !flight.open;
  for (const [index, preview] of previews) {
    if (!visible || index !== current) preview.pause();
    preview.classList.toggle("show", index === current && preview.readyState >= 2);
  }
  if (!visible) return;
  const index = current;
  if (!previews.has(index)) {
    const clip = document.createElement("video");
    clip.className = "preview";
    clip.muted = clip.playsInline = clip.loop = true;
    clip.setAttribute("aria-hidden", "true");
    clip.dataset.id = worlds[index];
    clip.onplaying = () => clip.classList.toggle("show", index === current);
    clip.src = "media/" + worlds[index] + "-flight.mp4";
    landscape.append(clip);
    previews.set(index,clip);
  }
  const active = previews.get(index);
  active.play().catch(error => {
    if (error.name === "AbortError" || current !== index || active !== previews.get(index)) return;
    active.remove();
    previews.delete(index);
    playing = false;
    updateMotion();
  });
}
function playPreview(enabled) {
  clearTimeout(auto);
  playing = enabled;
  updateMotion();
}
motion.onclick = () => {
  chosen = true;
  endTour();
  playPreview(!playing);
};
// Idle visits keep a still. Intentional movement over the scenery starts
// the small silent preview without ever starting the full reel or WebGPU.
const canPreview = () => !reduced.matches && !navigator.connection?.saveData &&
    !["slow-2g","2g","3g"].includes(navigator.connection?.effectiveType);
hero.addEventListener("pointermove", e => {
  if (e.pointerType === "mouse" && canPreview() && !chosen && !auto && !e.target.closest("button,a,.install")) {
    auto = setTimeout(() => playPreview(true), 700);
  }
});
reduced.addEventListener("change", () => { if (reduced.matches) playPreview(false); });
new IntersectionObserver(([entry]) => {
  inView = entry.isIntersecting;
  updateMotion();
}).observe(hero);
document.addEventListener("visibilitychange",updateMotion);
function loadStill(index) {
  const image = backgrounds[index];
  if (image.dataset.srcset) {
    image.srcset = image.dataset.srcset;
    delete image.dataset.srcset;
  }
}
// A new world sweeps in over the last one, and the page takes its light.
function select(index) {
  const previous = current;
  current = (index + worlds.length) % worlds.length;
  if (current === previous) return;
  const chosenIndex = current, incoming = backgrounds[current], name = $("#name");
  loadStill(current);
  buttons.forEach((button, i) => {
    button.setAttribute("aria-pressed", i === current);
    backgrounds[i].setAttribute("aria-hidden", i !== current);
  });
  name.textContent = names[current];
  name.classList.remove("swap");
  void name.offsetWidth;
  name.classList.add("swap");
  const arrive = () => {
    if (current !== chosenIndex) return;
    backgrounds.forEach((image, i) => {
      if (i !== chosenIndex && i !== previous) image.classList.remove("shown");
      image.classList.remove("enter");
    });
    incoming.classList.add("shown");
    void incoming.offsetWidth;
    incoming.classList.add("enter");
  };
  // Wait a moment for the full picture, so the sweep does not uncover a blurred one.
  Promise.race([incoming.decode?.().catch(() => {}), new Promise(done => setTimeout(done, 450))]).then(arrive);
  updateMotion();
}
for (const image of backgrounds) image.addEventListener("animationend", () => {
  image.classList.remove("enter");
  if (image === backgrounds[current]) backgrounds.forEach(other => other.classList.toggle("shown", other === image));
});
buttons.forEach((b, i) => {
  b.onclick = () => { endTour(); select(i); };
  b.onpointerenter = b.onfocus = () => loadStill(i);
  // The line under the current world has run out: show the next one.
  b.addEventListener("animationend", e => { if (e.pseudoElement === "::after" && hero.classList.contains("touring")) select(i + 1); });
});
const scene = $(".scene");
scene.addEventListener("pointerenter", () => { overScene = true; hold(); });
scene.addEventListener("pointerleave", () => { overScene = false; hold(); });
hero.addEventListener("focusin", hold);
hero.addEventListener("focusout", () => setTimeout(hold));
// The picture leans a little away from the pointer, like a view through a window.
const depth = $(".depth");
let driftX = 0, driftY = 0, aimX = 0, aimY = 0, drifting = 0, bounds;
function drift() {
  driftX += (aimX - driftX) * .07;
  driftY += (aimY - driftY) * .07;
  depth.style.transform = "translate3d(" + driftX.toFixed(2) + "px," + driftY.toFixed(2) + "px,0)";
  drifting = Math.abs(aimX - driftX) + Math.abs(aimY - driftY) > .05 ? requestAnimationFrame(drift) : 0;
}
function aim(x, y) {
  aimX = x; aimY = y;
  if (!drifting) drifting = requestAnimationFrame(drift);
}
hero.addEventListener("pointerenter", () => bounds = hero.getBoundingClientRect());
hero.addEventListener("pointermove", e => {
  if (e.pointerType !== "mouse" || !fine.matches || reduced.matches) return;
  bounds ??= hero.getBoundingClientRect();
  aim(-((e.clientX - bounds.left) / bounds.width - .5) * 28, -((e.clientY - bounds.top) / bounds.height - .5) * 18);
});
hero.addEventListener("pointerleave", () => aim(0, 0));
addEventListener("resize", () => bounds = null);
// A light follows the pointer along the rule of the row it is over.
for (const row of document.querySelectorAll(".draws dl div")) row.addEventListener("pointermove", e => {
  if (e.pointerType === "mouse") row.style.setProperty("--x", (e.clientX - row.getBoundingClientRect().left).toFixed(0) + "px");
});
// The header gains a ground once the page moves under it.
const top = $(".top");
let ticking = false;
function stick() { top.classList.toggle("stuck", scrollY > 24); ticking = false; }
addEventListener("scroll", () => { if (!ticking) { ticking = true; requestAnimationFrame(stick); } }, {passive: true});
stick();
// Slide between the Windows frame and the browser frame: drag anywhere on the picture, or use the arrow keys.
const compare = $(".compare"), pair = $(".pair"), range = pair.querySelector("input");
let touched = false;
function cut(value) {
  value = Math.max(0, Math.min(100, value));
  // The cut leans, so it travels a little past each edge to clear the picture.
  compare.style.setProperty("--cut", (-8 + value * 1.16).toFixed(2) + "%");
  pair.classList.toggle("far-left", value < 18);
  pair.classList.toggle("far-right", value > 82);
  return value;
}
range.oninput = () => { touched = true; cut(+range.value); };
const follow = e => {
  const box = pair.getBoundingClientRect();
  range.value = cut((e.clientX - box.left) / box.width * 100);
};
pair.addEventListener("pointerdown", e => {
  if (e.button) return;
  touched = true;
  pair.setPointerCapture(e.pointerId);
  pair.classList.add("dragging");
  follow(e);
});
pair.addEventListener("pointermove", e => { if (pair.hasPointerCapture(e.pointerId)) follow(e); });
for (const end of ["pointerup", "pointercancel"]) pair.addEventListener(end, () => pair.classList.remove("dragging"));
// Once, when the pictures arrive, the line moves by itself to show that it can.
function hint() {
  if (touched || reduced.matches) return;
  const stops = [50, 31, 66, 50], began = performance.now(), each = 620;
  const ease = t => t < .5 ? 4 * t * t * t : 1 - (-2 * t + 2) ** 3 / 2;
  (function step(now) {
    if (touched) return;
    const at = Math.min((now - began) / each, stops.length - 1 - 1e-6), leg = Math.floor(at);
    range.value = cut(stops[leg] + (stops[leg + 1] - stops[leg]) * ease(at - leg));
    if (at < stops.length - 1 - 1e-5) requestAnimationFrame(step);
    else range.value = cut(50);
  })(began);
}
// The agent's command is typed, then its answer prints.
function type(term) {
  const typed = term.querySelector(".typed"), text = typed.textContent;
  if (reduced.matches) return term.classList.add("ran");
  typed.textContent = "";
  term.classList.add("typing");
  let shown = 0;
  const key = setInterval(() => {
    typed.textContent = text.slice(0, ++shown);
    if (shown < text.length) return;
    clearInterval(key);
    setTimeout(() => { term.classList.remove("typing"); term.classList.add("ran"); }, 260);
  }, 34);
}
// Each piece arrives once, when it is reached.
const seen = new IntersectionObserver(entries => {
  for (const entry of entries) {
    if (!entry.isIntersecting) continue;
    const piece = entry.target;
    seen.unobserve(piece);
    piece.classList.add("seen");
    if (piece === pair) setTimeout(hint, 1100);
    if (piece.dataset.reveal === "type") type(piece);
  }
}, {rootMargin: "0px 0px -10% 0px", threshold: .15});
for (const piece of document.querySelectorAll("[data-reveal]")) seen.observe(piece);
// Each copy button takes the commands beside it, one on each line. Every shell reads that.
for (const copy of document.querySelectorAll(".copy")) {
  const copied = copy.querySelector("span");
  copy.onclick = async () => {
    const lines = [...copy.parentElement.querySelectorAll(".ln")].map(line => line.textContent).join("\n");
    try {
      await navigator.clipboard.writeText(lines);
      copied.textContent = "Copied";
      copy.classList.add("done");
    } catch { copied.textContent = "Select the lines to copy"; }
    setTimeout(() => { copied.textContent = "Copy"; copy.classList.remove("done"); }, 1800);
  };
}
function toggleMenu(show) {
  $("#links").classList.toggle("open", show);
  menu.setAttribute("aria-expanded", show);
}
menu.onclick = () => toggleMenu(!$("#links").classList.contains("open"));
document.addEventListener("click", e => {
  if (!menu.contains(e.target)) toggleMenu(false);
});
document.addEventListener("keydown", e => {
  if (e.key === "Escape") toggleMenu(false);
  if (e.altKey || e.ctrlKey || e.metaKey || document.querySelector("dialog[open]") || scrollY > innerHeight / 2) return;
  // In the install box the arrows choose a language or scroll a command.
  if (["ArrowRight", "ArrowLeft"].includes(e.key) && !e.target.closest?.(".install")) {
    e.preventDefault();
    endTour();
    select(current + (e.key === "ArrowRight" ? 1 : -1));
    if (buttons.includes(document.activeElement)) buttons[current].focus();
  }
});
let start;
$(".hero").addEventListener("touchstart", e => start = e.target.closest(".install") ? null : e.touches[0], {passive: true});
$(".hero").addEventListener("touchend", e => {
  if (!start) return;
  const dx = e.changedTouches[0].clientX - start.clientX;
  if (Math.abs(dx) > Math.max(50, Math.abs(e.changedTouches[0].clientY - start.clientY) * 2)) {
    endTour();
    select(current + (dx < 0 ? 1 : -1));
  }
  start = null;
});
for (const modal of [film, flight]) modal.querySelector(".close").onclick = () => modal.close();
function showFilm() {
  film.showModal();
  updateMotion();
  video.src = "media/raysynapse.mp4";
  video.play().catch(() => {});
}
$("#watch").onclick = showFilm;
film.onclose = () => { video.pause(); video.removeAttribute("src"); video.load(); updateMotion(); };
film.onclick = e => { if (e.target === film) film.close(); };
let session;
function stop() {
  session?.abort();
  session = null;
  if (document.fullscreenElement === document.documentElement) document.exitFullscreen().catch(() => {});
  if (document.pointerLockElement === $("canvas")) document.exitPointerLock();
  $(".hud").hidden = $(".touch").hidden = true;
  $("canvas").style.visibility = "hidden";
}
flight.onclose = () => {
  stop();
  updateMotion();
  const url = new URL(location.href);
  url.searchParams.delete("world");
  url.searchParams.delete("variant");
  history.replaceState(null, "", url);
};
async function enter(id = worlds[current], name = names[current]) {
  endTour();
  const request = session = new AbortController();
  const {signal} = request;
  flight.showModal();
  updateMotion();
  const url = new URL(location.href);
  url.searchParams.set("world", id);
  history.replaceState(null, "", url);
  $(".flight-id strong").textContent = name;
  flight.style.backgroundImage = `url("media/${id}.webp")`;
  const status = $("#status");
  status.textContent = "Preparing " + name + "…";
  function failed(error) {
    if (signal.aborted) return;
    console.error(error);
    stop();
    status.textContent = "This flight needs WebGPU. Try a current desktop browser with hardware acceleration, or watch the recorded flight.";
    const button = document.createElement("button");
    button.className = "btn go";
    button.textContent = "Watch reel";
    button.onclick = () => { flight.close(); showFilm(); };
    status.append(button);
  }
  try {
    const {play} = await import("./play.mjs");
    if (!signal.aborted) await play(id, signal, failed);
  } catch (error) { failed(error); }
}
$("#enter").onclick = () => enter();
const asked = new URLSearchParams(location.search).get("world"), linked = worlds.indexOf(asked);
if (linked !== -1) { select(linked); enter(); }
else if (Object.hasOwn(guests, asked)) enter(asked, guests[asked]);
// Start the turns only where motion and data are welcome.
else if (canPreview()) { hero.classList.add("touring"); hold(); }
