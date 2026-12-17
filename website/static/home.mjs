const $ = selector => document.querySelector(selector);
const worlds = ["heliopause", "choir", "meridian"];
const names = ["Heliopause", "The Drowned Choir", "Blue Meridian"];
const buttons = [...document.querySelectorAll(".thumb")];
const backgrounds = document.querySelectorAll(".back");
const menu = $(".menu"), film = $("#film"), flight = $("#flight"), video = $("#film video");
let current = 0;
const hero = $(".hero"), landscape = $(".landscape"), motion = $("#motion");
const reduced = matchMedia("(prefers-reduced-motion: reduce)");
const previews = new Map();
let playing = false, inView = true, auto, chosen = false;
function updateMotion() {
  const name = (playing ? "Pause" : "Play") + " scene preview";
  motion.title = name;
  $("#preview-label").textContent = playing ? "Previewing" : "Preview";
  motion.setAttribute("aria-label", name);
  motion.classList.toggle("running", playing);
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
    clip.ontimeupdate = () => {
      if (current === index && clip.duration) motion.style.setProperty("--time",clip.currentTime/clip.duration);
    };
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
  playPreview(!playing);
};
// Idle visits keep a still. Intentional movement over the scenery starts
// the small silent preview without ever starting the full reel or WebGPU.
const canPreview = () => !reduced.matches && !navigator.connection?.saveData &&
    !["slow-2g","2g","3g"].includes(navigator.connection?.effectiveType);
hero.addEventListener("pointermove", e => {
  if (e.pointerType === "mouse" && canPreview() && !chosen && !auto && !e.target.closest("button,a")) {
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
function select(index) {
  const previous = current;
  current = (index + worlds.length) % worlds.length;
  if (previous !== current) {
    motion.style.setProperty("--time",0);
    if (!reduced.matches) {
      $("#name").animate([{opacity:0,transform:"translateY(8px)"},{opacity:1,transform:"none"}],
        {duration:420,easing:"ease-out"});
      landscape.animate([{filter:"none"},{filter:"brightness(1.25) saturate(1.12)",offset:.35},{filter:"none"}],
        {duration:740,easing:"ease-out"});
    }
  }
  loadStill(current);
  buttons.forEach((button, i) => {
    button.setAttribute("aria-pressed", i === current);
    backgrounds[i].classList.toggle("shown", i === current);
    backgrounds[i].setAttribute("aria-hidden", i !== current);
  });
  $("#name").textContent = names[current];
  $("#counter").textContent = "0" + (current + 1);
  updateMotion();
}
buttons.forEach((b, i) => {
  b.onclick = () => select(i);
  b.onpointerenter = b.onfocus = () => loadStill(i);
});
const foot = new IntersectionObserver(entries => {
  if (!entries.some(entry => entry.isIntersecting)) return;
  $(".start").classList.add("ready");
  foot.disconnect();
}, { rootMargin: "200px" });
foot.observe($(".start"));
$("#prev").onclick = () => select(current - 1);
$("#next").onclick = () => select(current + 1);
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
  if (["ArrowRight", "ArrowLeft"].includes(e.key)) {
    e.preventDefault();
    select(current + (e.key === "ArrowRight" ? 1 : -1));
    if (buttons.includes(document.activeElement)) buttons[current].focus();
  }
});
let start;
$(".hero").addEventListener("touchstart", e => start = e.touches[0], {passive: true});
$(".hero").addEventListener("touchend", e => {
  if (!start) return;
  const dx = e.changedTouches[0].clientX - start.clientX;
  if (Math.abs(dx) > Math.max(50, Math.abs(e.changedTouches[0].clientY - start.clientY) * 2)) {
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
  history.replaceState(null, "", url);
};
async function enter() {
  const request = session = new AbortController();
  const {signal} = request;
  flight.showModal();
  updateMotion();
  const id = worlds[current];
  const url = new URL(location.href);
  url.searchParams.set("world", id);
  history.replaceState(null, "", url);
  $(".flight-id strong").textContent = names[current];
  const status = $("#status");
  status.textContent = "Preparing " + names[current] + "…";
  function failed(error) {
    if (signal.aborted) return;
    console.error(error);
    stop();
    status.textContent = "This flight needs WebGPU. Try a current desktop browser with hardware acceleration, or watch the recorded flight.";
    const button = document.createElement("button");
    button.className = "btn orange";
    button.textContent = "Watch reel";
    button.onclick = () => { flight.close(); showFilm(); };
    status.append(button);
  }
  try {
    const {play} = await import("./play.mjs");
    if (!signal.aborted) await play(id, signal, failed);
  } catch (error) { failed(error); }
}
$("#enter").onclick = enter;
const linked = worlds.indexOf(new URLSearchParams(location.search).get("world"));
if (linked !== -1) { select(linked); enter(); }
