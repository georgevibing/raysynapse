import {copyFileSync, existsSync, readFileSync, mkdirSync, writeFileSync} from "node:fs";
import {posix as path} from "node:path";
import {Marked, Renderer} from "marked";
import {brand, head, icon, site, repo} from "./layout.mjs";

const pages = [
  ["Start here", "", "Get started", "website/guides/start.md"],
  ["Start here", "starter", "Start your own game", "examples/starter/README.md"],
  ["Start here", "agents", "Build a game with an AI agent", "docs/agents.md"],
  ["Start here", "errors", "Starter error codes", "docs/errors.md"],
  ["Start here", "game-api", "Choose a rendering path", "docs/game-api.md"],
  ["Start here", "drawing", "Draw a planet", "docs/drawing.md"],
  ["Start here", "viewer", "Model viewer", "examples/model-viewer/README.md"],
  ["Start here", "relay", "Relay", "examples/relay/README.md"],
  ["Start here", "night-line", "Night Line", "examples/night-line/README.md"],
  ["Start here", "overview", "Build and install", "docs/build.md"],
  ["Start here", "dev", "Developer commands", "docs/dev.md"],
  ["Start here", "integration", "CMake integration", "engine/README.md"],
  ["Build a game", "stage", "Load and spawn models", "docs/stage.md"],
  ["Build a game", "crossing", "Signal Crossing", "examples/stage-check/README.md"],
  ["Build a game", "stage-recovery", "Recover animation and bound edits", "docs/stage-recovery.md"],
  ["Build a game", "animation-graph", "Drive a character with an animation graph", "docs/animation-graph.md"],
  ["Build a game", "reach", "Resolution and touch", "docs/reach.md"],
  ["Build a game", "sun-shadows", "Sun shadows over a level", "docs/sun-shadows.md"],
  ["Build a game", "ambient-occlusion", "Ambient occlusion", "docs/ambient-occlusion.md"],
  ["Build a game", "lighting-motion", "Small lights in motion", "docs/lighting-motion.md"],
  ["Build a game", "night-shift", "Play Night Shift", "docs/night-shift.md"],
  ["Build a game", "game", "Night Shift source", "examples/game/README.md"],
  ["Build a game", "clerk-motion", "Animate the clerk", "examples/game/author/kimodo/README.md"],
  ["Build a game", "game-review", "Check the WebGPU player", "examples/game/review.md"],
  ["Build a game", "orbit", "Tidal Relay source", "examples/orbit/README.md"],
  ["Build a game", "district", "Combine features in one level", "examples/district/README.md"],
  ["Build a game", "devices", "Devices and browsers", "docs/devices.md"],
  ["Build a game", "station-finishes", "Dress the station", "examples/game/surfaces.md"],
  ["Build a game", "game-measure", "Measure a shift", "examples/game/measure/README.md"],
  ["Build a game", "streaming", "Stream meshes and maps", "docs/streaming.md"],
  ["Build a game", "local-probes", "Bake a room", "docs/local-probes.md"],
  ["Build a game", "game-optics", "Focus and shutter", "docs/game-optics.md"],
  ["Build a game", "draw-tools", "Debug lines and transparency", "docs/draw-tools.md"],
  ["Build a game", "pipeline-cache", "Cache D3D12 pipelines", "docs/pipeline-cache.md"],
  ["Build a game", "gameplay", "Pooling, picking and attachments", "docs/gameplay.md"],
  ["Build a game", "cameras", "Orthographic cameras and projection", "docs/cameras.md"],
  ["Build a game", "forward", "Fog and flashlight", "docs/forward.md"],
  ["Build a game", "display", "Render targets, HUD and vsync", "docs/display.md"],
  ["Build a game", "shaders", "Surface shaders", "docs/shaders.md"],
  ["Build a game", "text", "Text and fonts", "docs/text.md"],
  ["Build a game", "kit-check", "Check shaders and text", "examples/kit-check/README.md"],
  ["Build a game", "frame-stats", "Frame statistics", "docs/frame-stats.md"],
  ["Build a game", "loading", "Loading", "docs/loading.md"],
  ["Build a game", "lod", "Level of detail", "docs/lod.md"],
  ["Build a game", "culling", "Culling", "docs/culling.md"],
  ["Build a game", "weather", "Weather", "docs/weather.md"],
  ["Build a game", "skinning", "Skinning", "docs/skinning.md"],
  ["Build a game", "skin-ranges", "Skinned vertex ranges", "docs/skin-ranges.md"],
  ["World flights", "flights", "Flight controls", "examples/worlds/README.md"],
  ...["heliopause","choir","meridian"].map((id, i) => ["World flights", id,
    ["Heliopause","The Drowned Choir","Blue Meridian"][i], "examples/worlds/"+id+".md"]),
  ["Geometry", "meshes", "Meshes and materials", "docs/meshes.md"],
  ["Geometry", "primitives", "Primitive shapes", "docs/primitives.md"],
  ["Geometry", "paths", "Paths and outlines", "docs/paths.md"],
  ["Core concepts", "render", "Frame and scene", "engine/render/README.md"],
  ["Core concepts", "selection", "Light selection example", "examples/light-selection/README.md"],
  ["Core concepts", "many-lights", "Many-light experiment", "docs/many-lights.md"],
  ["Core concepts", "assets", "Assets", "engine/assets/README.md"],
  ["Core concepts", "materials", "Materials", "engine/materials/README.md"],
  ["Core concepts", "animation", "Animation", "engine/animation/README.md"],
  ["Core concepts", "world", "Large worlds", "engine/world/README.md"],
  ["Graphics", "device", "Rendering on hardware", "engine/device/README.md"],
  ["Graphics", "d3d12", "Direct3D 12", "engine/device/d3d12/README.md"],
  ["Graphics", "webgpu", "WebGPU", "engine/device/webgpu/README.md"],
  ["Graphics", "upscale", "Reconstruction", "engine/device/d3d12/upscale/README.md"],
  ["Graphics", "meter", "Light meter", "engine/sample/README.md"],
  ["Studio", "controls", "Viewer controls", "docs/controls.md"],
  ["Studio", "finish", "Display finish", "docs/finish.md"],
  ["Studio", "exposure", "Automatic exposure", "docs/exposure.md"],
  ["Studio", "hdr-display", "HDR display output", "docs/hdr-display.md"],
  ["Studio", "finish-oracle", "Test colour and bloom", "docs/finish-oracle.md"],
  ["Studio", "optics", "Camera settings", "docs/optics.md"],
  ["Effects", "particle-lab", "Particle Lab", "examples/particle-lab/README.md"],
  ["Effects", "fx-events", "Contacts and events", "docs/fx-events.md"],
  ["Effects", "trails", "Trails and ribbons", "docs/trails.md"],
  ["Effects", "particle-batch", "Managed GPU particles", "docs/particle-batch.md"],
  ["Effects", "medium", "Scattering and refraction", "docs/medium.md"],
  ["Effects", "fx-runtime", "Particle emitters", "docs/fx-runtime.md"],
  ["Effects", "gpu-particles", "GPU particles", "docs/gpu-particles.md"],
  ["Effects", "flow", "Grid transport", "docs/flow.md"],
  ["Fire example", "last-coal", "The Last Coal", "examples/last-coal/README.md"],
  ["Fire example", "pyro", "Combustion and smoke", "docs/pyro.md"],
  ["Fire example", "brazier", "Build the brazier", "examples/last-coal/construction.md"],
  ["Fire example", "fire-surfaces", "Scanned stone and bark", "examples/last-coal/surfaces/README.md"],
  ["Fire example", "fire-audio", "Mix the fire", "examples/last-coal/audio/README.md"],
  ["Fire example", "fire-review", "Compare fire captures", "examples/last-coal/review/README.md"],
  ["Fire example", "fire-research", "Research and tests", "docs/last-coal-plan.md"],
  ["Studio", "fx", "Decals and dust", "docs/fx.md"],
  ["Studio", "playback", "Play an animation", "docs/playback.md"],
  ["Studio", "lens-reference", "Offline lens tests", "docs/lens-reference.md"],
  ["Studio", "quality-plan", "Quality presets", "docs/quality-plan.md"],
  ["Studio", "import", "Import report", "docs/import-report.md"],
  ["Studio", "review", "Review captures", "docs/viewer-review.md"],
  ["Studio", "motion-review", "Compare movement", "docs/motion-review.md"],
  ["Project", "roadmap", "Production roadmap", "docs/roadmap.md"],
  ["Project", "phase-review", "Phase 1 and 2 review", "docs/phase-review.md"],
  ["Project", "qualification", "Acceptance tests", "docs/qualification.md"],
  ["Project", "progress", "Test log", "docs/progress.md"],
  ["Project", "contributing", "Contributing", "CONTRIBUTING.md"],
  ["Project", "conduct", "Code of conduct", "CODE_OF_CONDUCT.md"],
  ["Project", "changes", "Release notes", "CHANGELOG.md"],
  ["Project", "releases", "Versions and checksums", "docs/releases.md"],
  ["Project", "security", "Report a vulnerability", "SECURITY.md"],
  ["Project", "notices", "Credits and licenses", "NOTICES.md"]
];
const clean = value => value.replace(/<[^>]+>/g,"").replaceAll("&amp;", "&").replaceAll("&gt;", ">").replaceAll("&lt;", "<").replaceAll("&quot;", '"').replaceAll("&#39;", "'");
const esc = value => value.replaceAll("&", "&amp;").replaceAll("<", "&lt;").replaceAll(">", "&gt;").replaceAll('"', "&quot;");
const route = id => id ? "docs/"+id+"/" : "docs/";

// Fail before writing any page so a partial site is never published.
function checkPages() {
 const problems = [];
 for (const column of [1, 2]) {
  const seen = new Set();
  for (const page of pages) {
   if (seen.has(page[column])) problems.push(`duplicate ${column === 1 ? "page id" : "title"} "${page[column]}" (${page[3]})`);
   seen.add(page[column]);
  }
 }
 for (const [, id, , source] of pages)
  if (!existsSync(source)) problems.push(`missing source ${source} for docs/${id}`);
 if (problems.length)
  throw new Error("Documentation navigation in website/docs.mjs is invalid:\n  " + problems.join("\n  ") +
   "\nAdd the missing files or remove their entries from pages.");
}

export function docs(output) {
 checkPages();
 const gameFrames = new Map([
  ["examples/game/counter.png", "media/night-shift-counter.png"],
  ["examples/game/salute.png", "media/night-shift-salute.png"]
 ]);
 for (const [source, target] of gameFrames) copyFileSync(source, output + "/" + target);
 const index = [];
 for (const [i,[group,id,name,source]] of pages.entries()) {
  const root = id ? "../../" : "../";
  const relative = slug => root + route(slug);
  const local = href => {
    if (href.startsWith(site)) return root + href.slice(site.length);
    if (!href || /^(#|https?:|mailto:)/.test(href)) return href;
    const [file, hash] = href.split("#");
    const location = path.normalize(path.join(path.dirname(source),file));
    const page = pages.find(p => p[3] === location || p[3] === location + "/README.md");
    if (gameFrames.has(location)) return root + gameFrames.get(location);
    if (location === "docs/rangefinder.png") return root + "media/viewer.webp";
    return (page ? relative(page[1]) : repo + "/blob/main/" + location) + (hash ? "#" + hash : "");
  };
  const parser = new Marked();
  const toc = [], seen = new Set();
  parser.use({renderer: {
    link(token) { return Renderer.prototype.link.call(this,{...token,href:local(token.href)}); },
    image(token) { return Renderer.prototype.image.call(this,{...token,href:local(token.href)}); },
    heading({tokens,depth}) {
      const title = this.parser.parseInline(tokens);
      const label = clean(title);
      const slug = label.toLowerCase().replace(/[^a-z0-9 _-]/g,"").replaceAll(" ","-");
      let anchor = slug;
      for(let n=1;seen.has(anchor);n++) anchor=slug+"-"+n;
      seen.add(anchor);
      if (depth===2) toc.push([anchor,esc(label)]);
      if (depth<=3) index.push([name,label,route(id)+"#"+anchor]);
      return `<h${depth} id="${anchor}">${title}<a class="hash" aria-label="Link to section" href="#${anchor}">#</a></h${depth}>`;
    },
    table(token) {return '<div class="table">'+Renderer.prototype.table.call(this,token)+'</div>';},
    code(token) {return `<div class="snippet"><button aria-label="Copy code">${icon("copy")}</button>${Renderer.prototype.code.call(this,token)}</div>`;}
  }});
  const body = parser.parse(readFileSync(source,"utf8"));
  const jump = (other,dir) => other ? `<a href="${relative(other[1])}"><small>${dir}</small>${other[2]}</a>` : '<span></span>';
  const html = head(name+" — RaySynapse Docs",root,"docs","Learn how to build and use RaySynapse. "+name+".") + `
<header><button id="nav" aria-expanded="false" aria-label="Documentation menu">${icon("menu")}</button>
${brand(root)}<a class="docs" href="${root}docs/">Docs</a>
<button id="search">${icon("search")}<span>Search docs</span><kbd>/</kbd></button>
<a class="github" href="${repo}">${icon("git")}<span>GitHub</span></a></header>
<div class="layout"><nav id="chapters" aria-label="Documentation">
${pages.map(([section,slug,label],j)=> (section!==pages[j-1]?.[0]?`<p class="micro">${section}</p>`:"")+`<a href="${relative(slug)}" ${slug===id?'aria-current="page"':''}>${label}</a>`).join("")}</nav>
<main id="main"><div class="trail micro">${group} &nbsp; / &nbsp; ${name}</div>
<article>${body}</article>
<div class="jumps">${jump(pages[i-1],"← Previous")}${jump(pages[i+1],"Next →")}</div></main>
<aside>${toc.length?'<p class="micro">On this page</p>':''}${toc.map(([a,t])=>`<a href="#${a}">${t}</a>`).join("")}
<a class="source" href="${repo}/blob/main/${source}">View source ${icon("external")}</a></aside></div>
<dialog id="finder" aria-label="Search documentation"><div>${icon("search")}<input type="search" aria-label="Search sections" placeholder="Search pages and sections" autofocus><button aria-label="Close search">${icon("close")}</button></div><ul></ul></dialog>
<script type="module" src="${root}docs.mjs"></script></body></html>`;
  mkdirSync(output+"/"+route(id),{recursive:true});
  writeFileSync(output+"/"+route(id)+"index.html",html);
 }
 writeFileSync(output+"/search.json", JSON.stringify(index));
 console.log("Generated",pages.length,"guides and",index.length,"search results");
}
