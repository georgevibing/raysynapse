import {execFileSync} from "node:child_process";
import {copyFileSync, existsSync, readdirSync, readFileSync, mkdirSync, writeFileSync} from "node:fs";
import {posix as path} from "node:path";
import {Marked, Renderer} from "marked";
import {brand, head, icon, site, repo} from "./layout.mjs";

const sources = [
  ["Build a game", "levels", "Build a level in Blender", "docs/levels.md"],
  ["Reference", "import-support", "Supported assets", "docs/import-support.md"],
  ["Start here", "features", "Feature matrix and tier costs", "docs/features.md"],
  ["Start here", "choose", "Choose your features", "docs/choose.md"],
  ["Start here", "glossary", "Glossary", "docs/glossary.md"],
  ["Start here", "fit", "Is it right for your game?", "docs/fit.md"],
  ["Start here", "tour", "Tour the demos", "docs/tour.md"],
  ["Start here", "examples", "Games and examples", "docs/examples.md"],
  ["Engineering record", "temporal-quality", "Temporal detail and memory budgets", "docs/engineering/temporal-quality.md"],
  ["Engineering record", "temporal-plan", "Temporal reconstruction controls", "docs/engineering/temporal-plan.md"],
  ["Engineering record", "measurements", "Feature measurements", "docs/engineering/measurements.md"],
  ["Start here", "", "Get started", "website/guides/start.md"],
  ["Start here", "distribution", "Install the C++ SDK", "docs/distribution.md"],
  ["Start here", "first-draw", "Draw from an installed package", "examples/installed/README.md"],
  ["Start here", "conan", "Install with Conan 2", "packaging/conan/README.md"],
  ["Start here", "starter", "Start your own game", "examples/starter/README.md"],
  ["Start here", "observatory", "Play Meridian", "examples/meridian/README.md"],
  ["Start here", "make-meridian", "Build the observatory", "docs/meridian.md"],
  ["Start here", "agents", "Build a game with an AI agent", "docs/agents.md"],
  ["Start here", "api", "API digest", "docs/api/index.md"],
  ["Start here", "recipes", "Starter recipes", "docs/recipes/index.md"],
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
  ["Build a game", "indirect-light", "Indirect light", "docs/indirect-light.md"],
  ["Build a game", "ambient-occlusion", "Ambient occlusion", "docs/ambient-occlusion.md"],
  ["Build a game", "fog", "Volumetric fog and light shafts", "docs/fog.md"],
  ["Build a game", "reflections", "Screen-space reflections", "docs/reflections.md"],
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
  ["Build a game", "terrain", "Heightfield terrain", "docs/terrain.md"],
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
  ["Studio", "finish-oracle", "Test colour and bloom", "docs/engineering/finish-oracle.md"],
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
  ["Fire example", "fire-research", "Research and tests", "docs/engineering/last-coal-plan.md"],
  ["Studio", "fx", "Decals and dust", "docs/fx.md"],
  ["Studio", "playback", "Play an animation", "docs/playback.md"],
  ["Studio", "lens-reference", "Offline lens tests", "docs/engineering/lens-reference.md"],
  ["Studio", "quality-plan", "Quality presets", "docs/engineering/quality-plan.md"],
  ["Studio", "import", "Import report", "docs/engineering/import-report.md"],
  ["Studio", "review", "Review captures", "docs/engineering/viewer-review.md"],
  ["Studio", "motion-review", "Compare movement", "docs/engineering/motion-review.md"],
  ["Project", "roadmap", "Production roadmap", "docs/roadmap.md"],
  ["Project", "phase-review", "Phase 1 and 2 review", "docs/engineering/phase-review.md"],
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

const OPTIONAL_IDS = new Set([
 "measurements", "quality-plan", "finish-oracle", "roadmap", "phase-review", "qualification", "progress", "fire-research",
 "motion-review", "lens-reference", "review", "import", "game-review",
 "game-measure", "fire-review", "changes", "releases", "notices",
 "conduct", "security", "contributing"
]);

const readingOrder = ['', 'starter', 'features', 'fit', 'agents', 'choose', 'glossary','observatory','make-meridian','tour','examples'];
const reference = new Set(['api','recipes','errors','game-api','dev','devices','overview','integration','kit-check','import-support','flow','pyro','medium','gpu-particles']);
const groups = ['Start here', 'Guides', 'Reference', 'Engineering record'];
export const pages = sources.map(([group, id, label, file]) => [
  groups[readingOrder.includes(id) ? 0 : OPTIONAL_IDS.has(id) || file.startsWith('docs/engineering/') ? 3 :
    reference.has(id) || file.startsWith('engine/') ? 2 : 1], id, label, file,
]).sort(([ga,a],[gb,b]) => groups.indexOf(ga) - groups.indexOf(gb) ||
  (ga === groups[0] ? readingOrder.indexOf(a) - readingOrder.indexOf(b) : 0));

function builtRevision() {
 if (existsSync("tools/revision.txt")) {
  const rev = readFileSync("tools/revision.txt", "utf8").trim();
  if (/^[0-9a-f]{7,40}$/i.test(rev)) return rev;
 }
 try {
  const rev = execFileSync("git", ["rev-parse", "HEAD"], {encoding: "utf8", stdio: ["ignore", "pipe", "ignore"]}).trim();
  if (/^[0-9a-f]{7,40}$/i.test(rev)) return rev;
 } catch {}
 return "main";
}

// Split Markdown into alternating prose vs fenced-code segments so multi-line links like
// `[forward\npass](../README.md)` are rewritten and validated as one unit while code blocks stay untouched (m-c).
function splitFencedSegments(markdown) {
 const lines = markdown.replace(/\r\n/g, "\n").split("\n");
 const segments = [];
 let fence = null;
 let buf = [];
 const flush = (code) => {
  if (buf.length) { segments.push({ code, text: buf.join("\n") }); buf = []; }
 };
 for (const line of lines) {
  const fm = /^\s*(`{3,}|~{3,})/.exec(line);
  if (fm) {
   const marker = fm[1][0];
   if (!fence) {
    flush(false);
    fence = { char: marker, len: fm[1].length };
    buf.push(line);
   } else if (fence.char === marker && fm[1].length >= fence.len && /^\s*(?:`{3,}|~{3,})\s*$/.test(line)) {
    buf.push(line);
    flush(true);
    fence = null;
   } else {
    buf.push(line);
   }
   continue;
  }
  buf.push(line);
 }
 flush(Boolean(fence));
 return segments;
}

// Find a CommonMark 6.1 closing backtick string of exact length `len` within `block`.
// Backslash escapes are not processed inside code spans.
function findClosingBackticks(block, from, len) {
 let i = from;
 while (i < block.length) {
  if (block[i] === "`") {
   const start = i;
   while (i < block.length && block[i] === "`") ++i;
   if (i - start === len) return start;
   continue;
  }
  ++i;
 }
 return -1;
}

function findClosingBracket(block, openBracket) {
 let depth = 0;
 let i = openBracket;
 while (i < block.length) {
  const ch = block[i];
  if (ch === "\\" && i + 1 < block.length) { i += 2; continue; }
  if (ch === "`") {
   const start = i;
   while (i < block.length && block[i] === "`") ++i;
   const len = i - start;
   const close = findClosingBackticks(block, i, len);
   if (close >= 0) i = close + len;
   continue;
  }
  if (ch === "[") { ++depth; ++i; continue; }
  if (ch === "]") {
   --depth;
   if (depth === 0) return i;
   ++i;
   continue;
  }
  ++i;
 }
 return -1;
}

function parseLinkDestination(block, openParen) {
 if (block[openParen] !== "(") return null;
 let i = openParen + 1;
 while (i < block.length && (block[i] === " " || block[i] === "\t")) ++i;
 if (i >= block.length || block[i] === "\n") return null;
 const hrefStart = i;
 let hrefEnd = i;
 if (block[i] === "<") {
  ++i;
  while (i < block.length && block[i] !== ">" && block[i] !== "\n") {
   if (block[i] === "\\" && i + 1 < block.length) i += 2;
   else ++i;
  }
  if (i >= block.length || block[i] !== ">") return null;
  hrefEnd = i + 1;
  i = hrefEnd;
 } else {
  let parens = 0;
  while (i < block.length && !/\s/.test(block[i])) {
   if (block[i] === "\\" && i + 1 < block.length) { i += 2; continue; }
   if (block[i] === "(") { ++parens; ++i; continue; }
   if (block[i] === ")") {
    if (parens === 0) break;
    --parens;
    ++i;
    continue;
   }
   ++i;
  }
  hrefEnd = i;
 }
 if (hrefEnd <= hrefStart) return null;
 while (i < block.length && block[i] !== ")" && block[i] !== "\n") {
  if (block[i] === "\\" && i + 1 < block.length) i += 2;
  else ++i;
 }
 if (i >= block.length || block[i] !== ")") return null;
 return { hrefStart, hrefEnd, closeParen: i };
}

// Walk one inline block (a paragraph or one GFM table cell) following CommonMark code spans (m-g):
// an unmatched backtick run is literal text, never hiding subsequent links.
function processInlineBlock(block, rewriteHref, collected) {
 let out = "";
 let i = 0;
 while (i < block.length) {
  const ch = block[i];
  if (ch === "\\" && i + 1 < block.length) {
   if (rewriteHref) out += block.slice(i, i + 2);
   i += 2;
   continue;
  }
  if (ch === "`") {
   const start = i;
   while (i < block.length && block[i] === "`") ++i;
   const len = i - start;
   const close = findClosingBackticks(block, i, len);
   const end = close >= 0 ? close + len : i;
   if (rewriteHref) out += block.slice(start, end);
   i = end;
   continue;
  }
  const bracketPos = ch === "[" ? i : (ch === "!" && block[i + 1] === "[" ? i + 1 : -1);
  if (bracketPos >= 0) {
   const closeBracket = findClosingBracket(block, bracketPos);
   if (closeBracket >= 0 && block[closeBracket + 1] === "(") {
    const dest = parseLinkDestination(block, closeBracket + 1);
    if (dest) {
     const href = block.slice(dest.hrefStart, dest.hrefEnd);
     if (collected) collected.push(href);
     if (rewriteHref) {
      out += block.slice(i, dest.hrefStart) + rewriteHref(href) + block.slice(dest.hrefEnd, dest.closeParen + 1);
     }
     i = dest.closeParen + 1;
     continue;
    }
   }
  }
  if (rewriteHref) out += ch;
  ++i;
 }
 return out;
}

// Split a GFM table row into cells on unescaped `|` while preserving delimiters losslessly.
function splitTableCells(row) {
 const parts = [];
 let start = 0;
 for (let i = 0; i < row.length; ++i) {
  if (row[i] === "\\" && i + 1 < row.length) { ++i; continue; }
  if (row[i] === "|") {
   parts.push({ cell: true, text: row.slice(start, i) });
   parts.push({ cell: false, text: "|" });
   start = i + 1;
  }
 }
 parts.push({ cell: true, text: row.slice(start) });
 return parts;
}

// Split non-fenced prose into paragraphs and GFM table rows so code spans cannot leak across
// blank lines or table cells, while multi-line paragraph links stay intact.
function processProseSegment(text, rewriteHref, collected) {
 const lines = text.split("\n");
 const outLines = [];
 let para = [];
 const flushPara = () => {
  if (!para.length) return;
  const block = para.join("\n");
  para = [];
  const processed = processInlineBlock(block, rewriteHref, collected);
  if (rewriteHref) {
   outLines.push(processed.replace(/^([ \t]{0,3}\[[^\]]+\]:[ \t]*)(\S+)(.*)$/gm,
    (full, prefix, href, rest) => `${prefix}${rewriteHref(href)}${rest}`));
  } else if (collected) {
   for (const refM of block.matchAll(/^[ \t]{0,3}\[[^\]]+\]:[ \t]*(\S+)/gm)) collected.push(refM[1]);
  }
 };
 for (const line of lines) {
  if (/^[ \t]*$/.test(line)) {
   flushPara();
   if (rewriteHref) outLines.push(line);
  } else if (/^[ \t]*\|/.test(line)) {
   flushPara();
   const cells = splitTableCells(line);
   const rebuilt = cells.map((p) => (p.cell ? processInlineBlock(p.text, rewriteHref, collected) : p.text)).join("");
   if (rewriteHref) outLines.push(rebuilt);
  } else {
   para.push(line);
  }
 }
 flushPara();
 return rewriteHref ? outLines.join("\n") : "";
}

// Rewrite Markdown links (including multi-line link labels) outside fenced code blocks and CommonMark code spans.
export function rewriteMarkdownLinks(markdown, rewriteHref) {
 return splitFencedSegments(markdown).map((seg) => (
  seg.code ? seg.text : processProseSegment(seg.text, rewriteHref, null)
 )).join("\n");
}

function makeMarkdownHrefRewriter(source, root, gameFrames, rev) {
 return (href) => {
  if (!href || /^(#|https?:|mailto:|data:)/i.test(href)) return href;
  const cleanRaw = href.replace(/^<|>$/g, "");
  const hashIdx = cleanRaw.indexOf("#");
  const filePart = hashIdx >= 0 ? cleanRaw.slice(0, hashIdx) : cleanRaw;
  const hash = hashIdx >= 0 ? cleanRaw.slice(hashIdx) : "";
  if (!filePart) return cleanRaw;
  const location = path.normalize(path.join(path.dirname(source), filePart)).replace(/^\/+/, "");
  if (gameFrames.has(location)) return root + gameFrames.get(location);
  if (location === "docs/rangefinder.png") return `${repo}/blob/${rev}/${location}`;
  if (/^docs\/(?:api|recipes)\/[^/]+\.md$/.test(location) && existsSync(location)) {
   return root + location + hash;
  }
  const page = pages.find(p => p[3] === location || p[3] === location + "/README.md");
  if (page) return root + route(page[1]) + "index.md" + hash;
  return `${repo}/blob/${rev}/${location}${hash}`;
 };
}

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
 const rev = builtRevision();
 const gameFrames = new Map([
  ["examples/meridian/windows.png", "media/meridian-d3d12.png"],
  ["examples/meridian/web.png", "media/meridian-webgpu.png"],
  ["docs/indirect-sun-4x.png", "media/indirect-sun-4x.png"],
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
    if (/^docs\/(?:api|recipes)\/[^/]+\.md$/.test(location) && existsSync(location)) {
      return root + location + (hash ? "#" + hash : "");
    }
    return (page ? relative(page[1]) : repo + "/blob/" + rev + "/" + location) + (hash ? "#" + hash : "");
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
  const rawMarkdown = readFileSync(source,"utf8");
  const body = parser.parse(rawMarkdown);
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
<a class="source" href="${repo}/blob/${rev}/${source}">View source ${icon("external")}</a></aside></div>
<dialog id="finder" aria-label="Search documentation"><div>${icon("search")}<input type="search" aria-label="Search sections" placeholder="Search pages and sections" autofocus><button aria-label="Close search">${icon("close")}</button></div><ul></ul></dialog>
<script type="module" src="${root}docs.mjs"></script></body></html>`;
  mkdirSync(output+"/"+route(id),{recursive:true});
  writeFileSync(output+"/"+route(id)+"index.html",html);
  // Plain Markdown copy beside every HTML guide with rewritten links that resolve in the built site (I8).
  const rewrittenMd = rewriteMarkdownLinks(rawMarkdown, makeMarkdownHrefRewriter(source, root, gameFrames, rev));
  writeFileSync(output+"/"+route(id)+"index.md", rewrittenMd);
 }
 writeFileSync(output+"/search.json", JSON.stringify(index));
 writeLlmsArtifacts(output, gameFrames, rev);
 console.log("Generated",pages.length,"guides and",index.length,"search results");
}

function firstSummaryLine(markdown, fallback) {
  const lines = markdown.replace(/\r\n/g, "\n").split("\n");
  let fence = null;
  for (const line of lines) {
    const fm = /^\s*(`{3,}|~{3,})/.exec(line);
    if (fm) {
      const ch = fm[1][0];
      if (!fence) fence = { ch, len: fm[1].length };
      else if (fence.ch === ch && fm[1].length >= fence.len) fence = null;
      continue;
    }
    if (fence) continue;
    const trimmed = line.trim();
    if (!trimmed || trimmed.startsWith("#") || trimmed.startsWith("<!--") || trimmed.startsWith(">") ||
        trimmed.startsWith("Target:") || trimmed.startsWith("Headers:") || trimmed.startsWith("Note:") ||
        trimmed.startsWith("|") || trimmed.startsWith("- ") || trimmed.startsWith("* ") ||
        /^\d+\.\s/.test(trimmed) || trimmed.startsWith("![")) continue;
    const cleaned = trimmed
      .replace(/\[([^\]]+)\]\([^)]+\)/g, "$1")
      .replace(/`([^`]+)`/g, "$1")
      .replace(/\*\*([^*]+)\*\*/g, "$1")
      .replace(/\s+/g, " ")
      .trim();
    if (cleaned.length < 25 || /^Follow\s/i.test(cleaned)) continue;
    return cleaned.length <= 160 ? cleaned : cleaned.slice(0, 157).replace(/\s+\S*$/, "") + "...";
  }
  return fallback;
}

export function writeLlmsArtifacts(output, gameFrames = new Map(), rev = builtRevision()) {
  // Copy API digest and starter recipes Markdown files with rewritten links into out/site/docs/{api,recipes}/.
  for (const dir of ["docs/api", "docs/recipes"]) {
    if (!existsSync(dir)) continue;
    mkdirSync(output + "/" + dir, { recursive: true });
    for (const file of readdirSync(dir)) {
      if (!file.endsWith(".md")) continue;
      const src = dir + "/" + file;
      const raw = readFileSync(src, "utf8");
      const rewritten = rewriteMarkdownLinks(raw, makeMarkdownHrefRewriter(src, "../../", gameFrames, rev));
      writeFileSync(output + "/" + src, rewritten);
    }
  }

  const apiFiles = existsSync("docs/api")
    ? readdirSync("docs/api").filter((f) => f.endsWith(".md") && f !== "index.md").sort()
    : [];
  const recipeFiles = existsSync("docs/recipes")
    ? readdirSync("docs/recipes").filter((f) => f.endsWith(".md") && f !== "index.md").sort()
    : [];

  // llms-full.txt: complete header-generated API digest + all compiled recipes concatenated.
  const fullParts = [
    "# RaySynapse — Complete API Digest and Starter Recipes",
    "",
    "Generated from public C++23 headers and compiled starter recipes. Browser rendering is WebGPU-only.",
    "Read [the starter](docs/starter/index.md), [feature choices](docs/choose/index.md), [tier costs](docs/features/index.md) and [the glossary](docs/glossary/index.md).",
    "",
  ];
  if (existsSync("docs/api/index.md")) {
    fullParts.push(readFileSync("docs/api/index.md", "utf8").trimEnd(), "", "---", "");
  }
  for (const f of apiFiles) {
    fullParts.push(readFileSync("docs/api/" + f, "utf8").trimEnd(), "", "---", "");
  }
  if (existsSync("docs/recipes/index.md")) {
    fullParts.push(readFileSync("docs/recipes/index.md", "utf8").trimEnd(), "", "---", "");
  }
  for (const f of recipeFiles) {
    fullParts.push(readFileSync("docs/recipes/" + f, "utf8").trimEnd(), "", "---", "");
  }
  writeFileSync(output + "/llms-full.txt", fullParts.join("\n") + "\n");

  // llms.txt: llmstxt.org layout (title, one-paragraph summary, core sections, and ## Optional for records).
  const llms = [
    "# RaySynapse",
    "",
    "> RaySynapse is a C++23 real-time 3D game renderer shipping the same C++ code, glTF models and Slang shaders on Windows Direct3D 12 and browser WebGPU (WebGPU-only). Every guide is served as plain Markdown (`index.md`) beside its HTML page; load `llms-full.txt` for the complete API digest and compiled starter recipes in one file.",
    "",
    "## Full reference",
    "- [Complete API digest and recipes](llms-full.txt): All header-generated API module digests and compiled starter recipes concatenated into one file.",
    "",
    "## API digest",
    "- [API digest index](docs/api/index.md): Module table, CMake targets, units and lookup commands.",
  ];
  for (const f of apiFiles) {
    const id = f.slice(0, -3);
    const md = readFileSync("docs/api/" + f, "utf8");
    const heading = /^#\s+(.+)$/m.exec(md)?.[1]?.trim() ?? id;
    llms.push(`- [${heading}](docs/api/${f}): Public C++23 API digest for \`${id}\`.`);
  }
  llms.push("", "## Starter recipes", "- [Starter recipes index](docs/recipes/index.md): Complete list of compiled starter recipes.");
  for (const f of recipeFiles) {
    const id = f.slice(0, -3);
    const md = readFileSync("docs/recipes/" + f, "utf8");
    const heading = /^#\s+(.+)$/m.exec(md)?.[1]?.trim() ?? id;
    const desc = firstSummaryLine(md, heading);
    llms.push(`- [${heading}](docs/recipes/${f}): ${desc}`);
  }
  const guidesList = [];
  const optionalList = [];
  const referenceList = [];
  for (const [group, id, name, source] of pages) {
    if (id === "api" || id === "recipes") continue;
    const mdPath = route(id) + "index.md";
    const desc = firstSummaryLine(readFileSync(source, "utf8"), `${group} — ${name}`);
    const entry = `- [${name}](${mdPath}): ${desc}`;
    if (group === "Engineering record") optionalList.push(entry);
    else if (group === "Reference") referenceList.push(entry);
    else guidesList.push(entry);
  }
  llms.push("", "## Guides", ...guidesList);
  llms.push("", "## Reference", ...referenceList);
  llms.push("", "## Optional", ...optionalList);
  writeFileSync(output + "/llms.txt", llms.join("\n") + "\n");
}

export function collectMarkdownLinks(markdown) {
  const hrefs = [];
  for (const seg of splitFencedSegments(markdown)) {
    if (seg.code) continue;
    processProseSegment(seg.text, null, hrefs);
  }
  return hrefs;
}

// Unpacked verbatim from the pinned release archive raysynapse-<version>-web.zip under out/site/viewer/.
// Its 15 unresolved relative links (examples/* and docs/engineering/last-coal-plan.md) are repository-root provenance
// pointers from NOTICES.md rather than generated site guide copies.
export const EXCLUDED_SITE_MD = new Set(["viewer/NOTICES.md"]);

// Verify llms.txt layout, every link in llms.txt AND every relative link in every Markdown copy
// across the built site (outside EXCLUDED_SITE_MD) resolves inside output (I8, m-g).
export function validateLlmsSite(output) {
  const errors = [];
  const llmsPath = output + "/llms.txt";
  const fullPath = output + "/llms-full.txt";
  if (!existsSync(llmsPath)) return ["Missing llms.txt"];
  if (!existsSync(fullPath)) errors.push("Missing llms-full.txt");
  const llms = readFileSync(llmsPath, "utf8");
  if (!/^# RaySynapse\b/m.test(llms)) errors.push("llms.txt missing '# RaySynapse' title");
  if (!/^> /m.test(llms)) errors.push("llms.txt missing blockquote summary");
  if (!/^## Optional\b/m.test(llms)) errors.push("llms.txt missing '## Optional' section");
  let linkCount = 0;
  for (const [, href] of llms.matchAll(/\[[^\]]+\]\(([^)\s]+)\)/g)) {
    ++linkCount;
    if (/^https?:\/\//i.test(href)) continue;
    const cleanHref = decodeURIComponent(href.split(/[?#]/)[0]);
    const target = output + "/" + cleanHref + (cleanHref.endsWith("/") ? "index.html" : "");
    if (!existsSync(target)) errors.push(`Broken llms.txt link: ${href}`);
  }
  if (linkCount < 40) errors.push(`llms.txt has too few links (${linkCount})`);

  const mdCopies = [];
  for (const [, id] of pages) {
    const rel = route(id) + "index.md";
    const mdCopy = output + "/" + rel;
    if (!existsSync(mdCopy)) errors.push(`Missing plain Markdown copy: ${mdCopy}`);
    else mdCopies.push(rel);
  }
  for (const dir of ["docs/api", "docs/recipes"]) {
    const absDir = output + "/" + dir;
    if (!existsSync(absDir)) continue;
    for (const f of readdirSync(absDir)) {
      if (f.endsWith(".md")) mdCopies.push(dir + "/" + f);
    }
  }
  for (const entry of readdirSync(output, { recursive: true })) {
    const rel = String(entry).replaceAll("\\", "/");
    if (rel.endsWith(".md") && !EXCLUDED_SITE_MD.has(rel)) mdCopies.push(rel);
  }
  const uniqueCopies = [...new Set(mdCopies)];
  for (const rel of uniqueCopies) {
    const text = readFileSync(output + "/" + rel, "utf8");
    const baseDir = path.dirname(rel);
    for (const rawHref of collectMarkdownLinks(text)) {
      const href = rawHref.replace(/^<|>$/g, "");
      if (!href || /^(#|https?:|mailto:|data:)/i.test(href)) continue;
      const cleanHref = decodeURIComponent(href.split(/[?#]/)[0]);
      if (!cleanHref) continue;
      const resolvedRel = path.normalize(path.join(baseDir, cleanHref));
      if (resolvedRel.startsWith("..")) {
        errors.push(`Escaping link in ${rel}: ${href}`);
        continue;
      }
      const target = output + "/" + resolvedRel + (resolvedRel.endsWith("/") ? "index.html" : "");
      if (!existsSync(target)) errors.push(`Broken link in ${rel}: ${href} -> ${resolvedRel}`);
    }
  }
  if (existsSync(fullPath)) {
    const fullText = readFileSync(fullPath, "utf8");
    if (!fullText.includes("engine::stage::Stage")) errors.push("llms-full.txt missing API digest content");
    if (!fullText.includes("setSunCascades")) errors.push("llms-full.txt missing sun cascades recipe/digest");
  }
  return errors;
}
