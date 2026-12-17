const $ = selector => document.querySelector(selector);
const worlds = ["heliopause", "choir", "meridian"];
const names = ["Heliopause", "The Drowned Choir", "Blue Meridian"];
const buttons = [...document.querySelectorAll(".thumb")];
const backgrounds = document.querySelectorAll(".back");
const menu = $(".menu"), film = $("#film"), flight = $("#flight"), video = $("video");
let current = 0;
function loadStill(index) {
  const image = backgrounds[index];
  if (image.dataset.srcset) {
    image.srcset = image.dataset.srcset;
    delete image.dataset.srcset;
  }
}
function select(index) {
  current = (index + worlds.length) % worlds.length;
  loadStill(current);
  buttons.forEach((button, i) => {
    button.setAttribute("aria-pressed", i === current);
    backgrounds[i].classList.toggle("shown", i === current);
    backgrounds[i].setAttribute("aria-hidden", i !== current);
  });
  $("#name").textContent = names[current];
  $("#counter").textContent = "0" + (current + 1);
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
  video.src = "media/raysynapse.mp4";
  video.play().catch(() => {});
}
$("#watch").onclick = showFilm;
film.onclose = () => { video.pause(); video.removeAttribute("src"); video.load(); };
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
  const url = new URL(location.href);
  url.searchParams.delete("world");
  history.replaceState(null, "", url);
};
async function enter() {
  const request = session = new AbortController();
  const {signal} = request;
  flight.showModal();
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
