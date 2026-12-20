const $ = s => document.querySelector(s);
const chapters = $("#chapters"), search = $("#finder"), input = search.querySelector("input");
const root = new URL("./",import.meta.url);
function nav(open) {
  chapters.classList.toggle("open",open);
  $("#nav").setAttribute("aria-expanded",open);
  if (open) chapters.querySelector("[aria-current]")?.scrollIntoView({block:"nearest"});
}
$("#nav").onclick = () => nav(!chapters.classList.contains("open"));
document.addEventListener("click", e => {
  if (!$("#nav").contains(e.target) && !chapters.contains(e.target)) nav(false);
});
const active = chapters.querySelector("[aria-current]");
if (active && active.offsetTop > chapters.offsetHeight - 80) chapters.scrollTop = active.offsetTop - 140;

let index;
function results() {
  const panel = search.querySelector("ul");
  const terms = input.value.toLowerCase().trim().split(/\s+/);
  panel.replaceChildren();
  for (const [page,title,path] of index) {
    if (!terms.every(t => (page+" "+title).toLowerCase().includes(t))) continue;
    const li = document.createElement("li"), link = document.createElement("a");
    const small = document.createElement("small");
    small.textContent = page;
    link.append(small,title);
    link.href = new URL(path,root);
    link.onclick = () => search.close();
    li.append(link);
    panel.append(li);
    if (panel.children.length >= 24) break;
  }
  if (!panel.children.length) panel.textContent = "No matching headings. Try a shorter search.";
  search.scrollTop = 0;
}
async function find() {
  search.showModal();
  input.select();
  try {
    index ??= await (await fetch(new URL("search.json",root))).json();
    results();
  } catch { search.querySelector("ul").textContent = "Search is unavailable. Use the chapter links instead."; }
}
$("#search").onclick = find;
$("#finder button").onclick = () => search.close();
input.oninput = () => { if (index) results(); };
document.onkeydown = e => {
  if (search.open) {
    if (e.key === "Enter" && e.target === input) $("#finder a")?.click();
    if (e.key === "ArrowDown" || e.key === "ArrowUp") {
      const links = [input, ...search.querySelectorAll("a")];
      links[(links.indexOf(document.activeElement)+(e.key==="ArrowUp"?-1:1)+links.length)%links.length].focus();
      e.preventDefault();
    }
  } else if (e.key === "/" || (e.key === "k" && (e.ctrlKey || e.metaKey))) {
    e.preventDefault(); find();
  } else if (e.key === "Escape") nav(false);
};
for (const button of document.querySelectorAll(".snippet button")) {
  const html = button.innerHTML;
  button.onclick = async () => {
    try {
      await navigator.clipboard.writeText(button.nextElementSibling.textContent);
      button.textContent = "Copied";
    } catch { button.textContent = "Select code to copy"; }
    setTimeout(() => button.innerHTML=html, 1600);
  };
}
const toc = [...document.querySelectorAll("aside a[href^='#']")];
function track() {
  const top = toc.filter(a => document.getElementById(a.hash.slice(1))?.getBoundingClientRect().top <= 148).at(-1);
  for (const a of toc) a.classList.toggle("current", a === top);
}
addEventListener("scroll",track,{passive:true});
track();

// The long first page moved to the examples tour. Preserve bookmarked sections.
if (/\/docs\/(?:index\.html)?$/.test(location.pathname) && ["start-your-own-game","see-what-it-can-do","play-night-shift","rescue-buoys-in-tidal-relay","open-a-model","fly-through-a-world","build-your-first-frame","add-it-to-your-project","what-the-alpha-covers"].includes(location.hash.slice(1))) {
  location.replace('tour/' + location.hash);
}
