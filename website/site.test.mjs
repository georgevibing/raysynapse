import {createHash} from "node:crypto";
import {test} from "node:test";
import assert from "node:assert/strict";
import {existsSync, readFileSync, readdirSync, statSync} from "node:fs";
import {spawn} from "node:child_process";
import {once} from "node:events";
import {guests, site, worlds} from "./layout.mjs";
import {groups, hiddenGroups, pages, validateLlmsSite} from "./docs.mjs";

const base = site;
const output = "out/site/";
test("generated pages and headings work at a project subpath", () => {
  const links = [];
  const problems = [];
  const pages = readdirSync(output, {recursive:true}).map(s => s.replaceAll("\\","/"))
    .filter(p=>p.endsWith("index.html") && p !== "viewer/index.html");
  assert.ok(pages.length >= 27);
  for (const file of pages) {
    const html = readFileSync(output+file,"utf8");
    assert.match(html,/<h1[ >]/,file);
    const preview = file === "last-coal/index.html" ? "last-coal.webp" : "share.jpg";
    assert.ok(html.includes(`content="${site}media/${preview}"`),file);
    assert.ok(existsSync(output+"media/"+preview),preview);
    for (const [,url] of html.matchAll(/(?:href|src)="([^"]+)"/g)) links.push([file,url]);
  }
  for(const [,,url] of JSON.parse(readFileSync(output+"search.json","utf8"))) links.push(["index.html",url]);
  for (const [file, link] of links) {
    if (link.startsWith("data:image/") || link === "data:,") continue;
    const url = new URL(link,base+file);
    if(url.origin !== new URL(base).origin) continue;
    const relative = url.href.split(/[?#]/)[0].slice(base.length);
    const target = output+relative+(relative.endsWith("/") || !relative ? "index.html" : "");
    if (!url.href.startsWith(base) || !existsSync(target) ||
        (url.hash && !readFileSync(target,"utf8").includes('id="'+url.hash.slice(1)+'"'))) {
      problems.push(file+" -> "+link);
    }
  }
  assert.deepEqual(problems,[]);
});
test("Night Shift guides show local player captures and link to the motion recipe", () => {
  for (const id of ["game", "night-shift"]) {
    const html = readFileSync(output+"docs/"+id+"/index.html","utf8");
    for (const frame of ["salute", "counter"]) {
      const file = "media/night-shift-"+frame+".png";
      assert.ok(html.includes('src="../../'+file+'"'),id+" "+frame);
      assert.ok(readFileSync(output+file).equals(readFileSync("examples/game/"+frame+".png")));
    }
  }
  assert.ok(readFileSync(output+"search.json","utf8").includes("docs/clerk-motion/"));
});
test("the start guide links the game API and search finds its frame and compatibility guides", () => {
  const start = readFileSync(output+"docs/index.html", "utf8");
  assert.match(start, /href="[^"]*game-api\/"/);
  const links = new Set(JSON.parse(readFileSync(output+"search.json", "utf8")).map(entry => entry[2]));
  for (const anchor of ["what-happens-every-frame", "which-features-work-together"])
    assert.ok(links.has("docs/game-api/#" + anchor), anchor);
});

test("drawing guides are searchable and the viewer ships all its modules", () => {
  const index = readFileSync(output+"search.json","utf8");
  for (const id of ["drawing","meshes","primitives","paths"])
    assert.ok(index.includes("docs/"+id+"/"), id);
  for (const name of ["camera","import-report","pack-glb","quality","studio","viewer-ui"]) {
    assert.ok(statSync(output+"viewer/"+name+".mjs").size>0, name);
    assert.ok(statSync(output+"studio/"+name+".mjs").size>0, name);
  }
  assert.ok(statSync(output+"studio/glb-camera.mjs").size>0);
  assert.match(readFileSync(output+"studio/index.html","utf8"), /btn-file-camera/);
  for (const file of ["viewer.js","viewer.wasm","viewer.data","styles.css"])
    assert.ok(statSync(output+"studio/"+file).size>0, file);
  assert.match(readFileSync(output+"docs/drawing/index.html","utf8"), /viewer\/\?orrery/);
});
test("both games are playable from their own project paths with local shaders", () => {
  const home=readFileSync(output+"index.html","utf8");
  for (const [page,name] of [["night-shift","game"],["tidal-relay","orbit"]]) {
    const dir=output+page+"/";
    assert.ok(home.includes('href="'+page+'/'));
    for (const suffix of [".wasm",".js",".mjs",".data"])
      assert.ok(statSync(dir+name+suffix).size > 0, name+suffix);
    assert.ok(readFileSync(dir+"index.html","utf8").includes(name+".mjs"));
  }
  assert.ok(existsSync(output+"night-shift/input.mjs"));
  assert.ok(existsSync(output+"night-shift/station.mjs"));
  assert.doesNotMatch(home,/game\.data|orbit\.data/);
});
test("the starter game, District, Sound Walk, Physics Yard and Toy Town are hosted under their own paths and check the browser first", () => {
  for (const game of ["starter","district","sound-walk","physics-yard","toy-town"]) {
    for (const file of ["index.html","host.js","support.js","game.js","game.wasm","game.data"])
      assert.ok(statSync(output+game+"/"+file).size > 0, game+"/"+file);
    const page=readFileSync(output+game+"/index.html","utf8");
    assert.match(page,/src="\.\/host\.js"/);
    assert.doesNotMatch(page,/(?:src|href)="\//);
    // Each hosted game carries the licences of what is built into it.
    for (const file of ["NOTICES.txt","RaySynapse.txt","GLM.txt","stb_truetype.txt","Emscripten.txt","Emdawnwebgpu.txt","fonts-OFL.txt"])
      assert.ok(statSync(output+game+"/licenses/"+file).size > 0, game+"/licenses/"+file);
    // A game that plays sound carries the two readers of sound files and the head for headphones.
    for (const file of ["stb_vorbis.txt","dr_mp3.txt","SADIE-II.txt"])
      assert.equal(existsSync(output+game+"/licenses/"+file), ["starter","sound-walk"].includes(game), game+"/licenses/"+file);
    assert.equal(existsSync(output+game+"/licenses/JoltPhysics.txt"), game === "physics-yard", game+" Jolt Physics licence");
    assert.equal(existsSync(output+game+"/licenses/Recast.txt"), game === "toy-town", game+" Recast licence");
    const notices=readFileSync(output+game+"/licenses/NOTICES.txt","utf8");
    assert.doesNotMatch(notices,/was not found/);
    // The texture transcoder is optional. Its licence ships exactly when the build has it.
    const transcoder=!/^ENGINE_BASIS_TRANSCODER:[^=]*=(?:OFF|FALSE|NO|0)\s*$/im.test(readFileSync("out/"+game+"-web/CMakeCache.txt","utf8"));
    assert.equal(existsSync(output+game+"/licenses/BasisUniversal.txt"),transcoder,game+" Basis Universal licence");
    assert.equal(/Basis Universal/.test(notices),transcoder);
  }
  // The download a player waits for. The guides state it.
  assert.ok(statSync(output+"district/game.data").size < 10*1024*1024);
  assert.ok(statSync(output+"sound-walk/game.data").size < 8*1024*1024);
  assert.ok(statSync(output+"physics-yard/game.data").size < 5*1024*1024);
  assert.ok(statSync(output+"toy-town/game.data").size < 3*1024*1024);
});
test("particle editor has a local simulation, GPU kernels and searchable guides", () => {
  const html=readFileSync(output+"index.html","utf8");
  assert.match(html,/href="particle-lab\/"/);
  assert.doesNotMatch(html,/lab\.wasm|particleStep\.wgsl|editor\.mjs/);
  const dir=output+"particle-lab/";
  assert.match(readFileSync(dir+"index.html","utf8"),/href="\.\.\/docs\/particle-lab\/"/);
  for(const name of ["lab.wasm","lab.js","lab.css","editor.mjs","preset.mjs","particles.mjs","gpu.mjs","graph.mjs","canvas.mjs","labVertex.wgsl","particleInteract.wgsl",
    ...["Step","Keys","Histogram","Prefix","Scatter","Indirect"].map(n=>"particle"+n+".wgsl")]) {
    assert.ok(statSync(dir+name).size>0,name);
  }
  for(const guide of ["particle-lab","particle-batch","medium","trails","fx-events"])
    assert.ok(readFileSync(output+"search.json","utf8").includes("docs/"+guide+"/"),guide);
});
test("fire uses local shaders, a lightweight poster and an optional recording", () => {
  const html = readFileSync(output+"index.html","utf8");
  assert.match(html,/href="last-coal\/\?hearth&amp;scatter&amp;refraction&amp;water&amp;shore"/);
  assert.match(html,/src="media\/last-coal.webp" loading="lazy"/);
  assert.doesNotMatch(html,/last-coal\.(mp4|js|wasm)/);
  assert.ok(statSync(output+"media/last-coal.webp").size < 225*1024);
  const clip = statSync(output+"media/last-coal.mp4").size;
  assert.ok(clip > 0 && clip < 12*1024*1024);
  const player = output+"last-coal/";
  assert.doesNotMatch(html,/\.mp3|sound\.mjs/);
  const audio = JSON.parse(readFileSync("examples/last-coal/audio/sources.json","utf8"));
  const sha = path => createHash("sha256").update(readFileSync(path)).digest("hex");
  assert.equal(sha(output+"media/last-coal.mp4"),audio.recording.sha256);
  assert.equal(sha(output+"media/last-coal.webp"),audio.recording.poster.sha256);
  const bytes = ["fire","embers","wind","score"].map(stem => {
    const file = stem+".mp3";
    const path = player+"audio/"+file;
    assert.equal(sha(path),audio.outputs[file],file);
    assert.ok(audio.sources.some(s => s.output === file && s.license === "CC0-1.0"));
    return statSync(path).size;
  });
  assert.ok(bytes.every(size => size > 100000) && bytes.reduce((a,b) => a+b) < 3*1024*1024);
  assert.match(readFileSync(player+"sound.mjs","utf8"),/_soundFile/);
  const fallback = readFileSync(player+"index.html","utf8");
  assert.ok(fallback.includes('url("../media/last-coal.webp")'));
  assert.ok(fallback.includes('id="hearth"'));
  assert.ok(fallback.includes('id="water"'));
  assert.ok(fallback.includes('id="fallback">Watch recording</button>'));
  for (const kernel of ["advectMain","divergenceMain","pressureMain","projectMain","lightMain","particleStep","particleKeys","particleHistogram","particlePrefix","particleScatter","particleIndirect",
      "meshVS","meshPS","wetVS","mirrorVS","wetPS","screenVS","compositePS","moteVS","motePS"]) {
    assert.ok(readFileSync(player+kernel+".wgsl","utf8").includes("fn "+kernel+"("),kernel);
  }
  assert.equal(statSync(player+"coal.bin").size, 5592400);
  assert.ok(statSync(player+"last-coal.wasm").size < 576*1024);
  assert.match(readFileSync(player+"player.mjs","utf8"),/\.\.\/media\/last-coal\.mp4/);
  const results = JSON.parse(readFileSync(output+"search.json","utf8"));
  for (const guide of ["last-coal","pyro","gpu-particles","flow","fx-runtime","fire-audio","fire-review","fire-research"]) {
    assert.ok(results.some(([,,url])=>url.startsWith("docs/"+guide+"/")),guide);
  }
});

test("first visit keeps video and GPU work optional", () => {
  const html = readFileSync(output+"index.html","utf8");
  assert.doesNotMatch(html,/<video[^>]+src=|<script[^>]+src="[^"]*play.mjs/);
  assert.match(html,/preload="none"/);
  assert.ok(statSync(output+"media/share.jpg").size < 300*1024);
  for(const [id] of worlds) {
    assert.ok(statSync(output+"media/"+id+"-small.webp").size < 225*1024);
    assert.ok(statSync(output+"media/"+id+".webp").size < 650*1024);
  }
  for(const [id] of guests) assert.ok(statSync(output+"media/"+id+".webp").size < 650*1024);
  assert.ok(statSync(output+"media/raysynapse.mp4").size < 18*1024*1024);
});

test("each world is one download within its budget and brings its player", async () => {
  for (const name of ["player.mjs","unpack.mjs","pace.mjs","support.js"]) assert.ok(statSync(output+"worlds/"+name).size>0,name);
  const {unpack} = await import("../examples/worlds/unpack.mjs");
  // The worlds of the first screen stay small. A scene behind its own link may take longer to arrive.
  for (const [id,limit] of [...worlds.map(([id])=>[id,25]),...guests.map(([id])=>[id,40])]) {
    const sizes = ["world.js","world.wasm","world.data"].map(name=>statSync(output+"worlds/"+id+"/"+name).size);
    assert.ok(sizes.every(size=>size>0) && sizes.reduce((sum,size)=>sum+size) < limit*1024*1024,id+" "+sizes);
    const packed = readFileSync(output+"worlds/"+id+"/world.data");
    const whole = await unpack(packed.buffer.slice(packed.byteOffset,packed.byteOffset+packed.length));
    assert.ok(whole.byteLength > packed.length,id);
  }
  assert.match(readFileSync(output+"play.mjs","utf8"),/from "\.\/worlds\/player\.mjs"/);
  for (const file of ["NOTICES.txt","RaySynapse.txt","GLM.txt","BasisUniversal.txt","Emscripten.txt","Emdawnwebgpu.txt"])
    assert.ok(statSync(output+"worlds/licenses/"+file).size > 0,file);
  assert.doesNotMatch(readFileSync(output+"worlds/licenses/NOTICES.txt","utf8"),/was not found/);
});

test("a scene that the first screen does not show opens by its address, and its film from the row of frames", () => {
  const home = readFileSync(output+"home.mjs","utf8"), play = readFileSync(output+"play.mjs","utf8");
  for (const [id,name] of guests) {
    assert.ok(home.includes(`${id}: "${name}"`),id);
    assert.match(play,new RegExp(`^    ${id}: \\[`,"m"),id+" has a moment on the timeline");
    const page = readFileSync(output+"index.html","utf8");
    assert.ok(!page.slice(0,page.indexOf('<section class="play"')).includes(name),name);
  }
});

test("the film of Salt Flats plays from its picture, live", () => {
  const page = readFileSync(output+"index.html","utf8");
  assert.match(page,/<a href="\?world=flats&amp;variant=film"[^>]*><img src="media\/flats-film\.webp"/);
  assert.ok(statSync(output+"media/flats-film.webp").size < 400*1024);
  assert.match(readFileSync("examples/worlds/flats/scene.hpp","utf8"),/name == "film"/);
  assert.match(readFileSync(output+"play.mjs","utf8"),/^    film: \[/m);
  // Closing the film leaves nothing of it in the address, or the next world would ask for it.
  assert.match(readFileSync(output+"home.mjs","utf8"),/searchParams\.delete\("variant"\)/);
});

test("each motion preview is optional and fits its transfer budget", () => {
  const html = readFileSync(output+"index.html","utf8");
  assert.doesNotMatch(html,/-flight\.mp4/);
  assert.match(html,/id="motion"/);
  assert.match(html,/id="moment"/);
  for(const [id] of worlds) {
    const size = statSync(output+"media/"+id+"-flight.mp4").size;
    assert.ok(size>0 && size<3*1024*1024,id);
  }
});

test("the local player can seek to the end of the reel", {timeout: 10000}, async t => {
  const server = spawn(process.execPath, ["website/serve.mjs","0"]);
  t.after(() => server.kill());
  const [message] = await once(server.stdout,"data");
  const path = "media/raysynapse.mp4";
  const url = new URL(path,message.toString().trim());
  const size = statSync(output+path).size;
  const tail = await fetch(url,{headers:{Range:"bytes=-512"}});
  assert.equal(tail.status,206);
  assert.equal(tail.headers.get("content-range"),"bytes "+(size-512)+"-"+(size-1)+"/"+size);
  assert.deepEqual(Buffer.from(await tail.arrayBuffer()),readFileSync(output+path).subarray(-512));
  const beyond = await fetch(url,{headers:{Range:"bytes="+size+"-"}});
  assert.equal(beyond.status,416);
  assert.equal(beyond.headers.get("content-range"),"bytes */"+size);
});

test("llms.txt, llms-full.txt and plain Markdown guide copies resolve cleanly", () => {
  assert.deepEqual(validateLlmsSite("out/site"), []);
});

// AGENTS.md, "The site keeps one look and tracks nobody".
test("the landing page keeps its sections in order, stays short and links privacy", () => {
  const home = readFileSync(output+"index.html","utf8");
  const page = home.slice(home.indexOf("<header"), home.indexOf("<dialog"));
  const headings = [...page.matchAll(/<h[12][^>]*>([\s\S]*?)<\/h[12]>/g)]
    .map(match => match[1].replace(/<[^>]+>/g,"").replace(/&#8209;/g,"-").replace(/&nbsp;/g," "));
  assert.deepEqual(headings.slice(0,6), ["A renderer for real-time 3D games.", "One game. Two screens.",
    "You keep the game. It draws the frame.", "Made for agents.", "Play what it draws.", "Three commands to a game you can play."]);
  const words = page.replace(/<script[\s\S]*?<\/script>|<svg[\s\S]*?<\/svg>|<pre[\s\S]*?<\/pre>/g," ")
    .replace(/<[^>]+>/g," ").replace(/&[a-z#0-9]+;/g," ").split(/\s+/).filter(Boolean);
  assert.ok(words.length <= 480, "The landing page has "+words.length+" words. Move detail into a guide.");
  assert.match(home, /href="(?:\.\/)?docs\/privacy\/"/);
  assert.match(home, /href="(?:\.\/)?docs\/agents\/"/);
  assert.match(home, /href="llms\.txt"/);
  // A scene with its own shaders says so beside the picture.
  assert.match(home, /adds its own shaders/);
  assert.match(home, />Experimental</);
});
test("the first screen offers npm first and C++ beside it, with logos and without the script", () => {
  const home = readFileSync(output+"index.html","utf8"), css = readFileSync(output+"home.css","utf8");
  const hero = home.slice(home.indexOf('<section id="worlds"'), home.indexOf('<section class="screens"'));
  const box = hero.slice(hero.indexOf('<div class="install"'), hero.indexOf('<div class="scene"'));
  assert.equal(home.match(/class="install"/g).length, 1);
  assert.ok(box.length > 0, "The install box is on the first screen");
  // A choice is a logo and a name. The first language is chosen.
  const names = [...box.matchAll(/<(?:label|span class="only")>(?:<input type="radio"[^>]*?( checked)?>)?<svg[\s\S]*?<\/svg>([^<]+)</g)].map(match => match[2] + (match[1] ?? ""));
  assert.deepEqual(names, ["TypeScript checked", "npm", "C++", "vcpkg checked", "Conan"]);
  assert.match(box, /<span class="ln">npm install raysynapse<\/span>/);
  assert.equal(box.match(/class="copy"/g).length, 3);
  assert.equal(box.match(/<a class="more" href="docs\//g).length, 3);
  assert.match(css, /label:has\(:checked\)\)\+\.tab\{visibility:inherit/);
  assert.match(readFileSync("AGENTS.md","utf8"), /The first screen says how to install it/);
});
test("no page asks another server for anything and the privacy page says so", () => {
  const loads = [];
  for (const file of readdirSync(output,{recursive:true}).map(s => s.replaceAll("\\","/"))) {
    if (!/\.(?:html|css)$/.test(file)) continue;
    const text = readFileSync(output+file,"utf8");
    for (const match of text.matchAll(/<(?:script|img|video|audio|source|iframe|embed|object|link)\b[^>]*?\b(?:src|href|data|poster)="(https?:[^"]+)"|url\(\s*["']?(https?:[^"')]+)|@import\s+["'](https?:[^"']+)/g)) {
      if (/^<link\b[^>]*rel="canonical"/.test(match[0])) continue;
      loads.push(file+" loads "+(match[1] ?? match[2] ?? match[3]));
    }
    assert.doesNotMatch(text, /googletagmanager|google-analytics|gtag\(|plausible\.io|document\.cookie\s*=/, file);
  }
  assert.deepEqual(loads, []);
  const privacy = readFileSync(output+"docs/privacy/index.html","utf8");
  for (const promise of ["No cookies", "No analytics", "Nothing from other servers"]) assert.ok(privacy.includes(promise), promise);
  assert.match(readFileSync(output+"docs/fog/index.html","utf8"), /href="\.\.\/\.\.\/docs\/privacy\/"/);
});
// AGENTS.md, "One look".
test("the ground is black or white, follows the system setting and carries no gradient", () => {
  const strip = file => readFileSync(output+file,"utf8").replace(/\/\*[\s\S]*?\*\//g,"");
  const base = strip("base.css"), all = base+strip("home.css")+strip("docs.css");
  // Neutral tokens only: a hue would tint the ground.
  assert.doesNotMatch(all, /oklch\(|hsl\(|--hue|data-world/);
  const tokens = [...base.matchAll(/--(water|deep|shoal|pit|chalk|mist|line|soft|veil):(#[0-9a-f]+)/g)];
  assert.ok(tokens.length >= 27);
  for (const [, name, value] of tokens) {
    const hex = value.length < 6 ? value[1].repeat(2)+value[2].repeat(2)+value[3].repeat(2) : value.slice(1,7);
    assert.ok(hex.slice(0,2) === hex.slice(2,4) && hex.slice(2,4) === hex.slice(4,6), "--"+name+" "+value+" is not a neutral grey");
  }
  assert.match(base, /:root\{color-scheme:dark;\s*--water:#000;/);
  assert.match(base, /@media\(prefers-color-scheme:light\)\{:root\{color-scheme:light;\s*--water:#fff;/);
  // A section, the page and the footer are a flat colour.
  for (const [, selector, body] of all.matchAll(/([^{}]+)\{([^{}]*)\}/g))
    if (/gradient\(/.test(body)) assert.match(selector, /:after|:before|\.frames span|\.link|\.more/, "a gradient sits behind content: "+selector.trim());
  assert.match(readFileSync(output+"index.html","utf8"), /Made by <a href="https:\/\/x\.com\/georgevibing"/);
  assert.match(readFileSync(output+"docs/index.html","utf8"), /Made by <a href="https:\/\/x\.com\/georgevibing"/);
});
// AGENTS.md, "Motion has a reason".
test("landing motion is optional, answers a hovering pointer only and uses no library", () => {
  const css = (readFileSync(output+"home.css","utf8")+readFileSync(output+"base.css","utf8")).replace(/\/\*[\s\S]*?\*\//g,"");
  const script = readFileSync(output+"home.mjs","utf8");
  // Nothing is hidden unless the script has run and can show it again.
  for (const [, selector, body] of css.matchAll(/([^{}]+)\{([^{}]*)\}/g))
    if (selector.includes("[data-reveal") && /opacity:0|scaleX\(0\)/.test(body)) assert.ok(selector.trim().startsWith(".js "), selector);
  assert.match(script, /document\.documentElement\.classList\.add\("js"\)/);
  assert.match(css, /@media\(prefers-reduced-motion:reduce\)/);
  assert.match(script, /prefers-reduced-motion: reduce/);
  // Hover effects sit inside the block for a pointer that hovers.
  const rest = css.replace(/@media\(hover:hover\) and \(pointer:fine\)\{(?:[^{}]*\{[^{}]*\})*[^{}]*\}/g, "");
  assert.doesNotMatch(rest, /:hover/);
  assert.doesNotMatch(css, /transition:all|ease-in(?!-out)|bounce|elastic/);
  assert.doesNotMatch(script, /from "(?!\.\/)|gsap|framer|"wheel"/);
  // The worlds take turns only where motion and data are welcome.
  assert.match(script, /canPreview\(\)\) \{ hero\.classList\.add\("touring"\)/);
});
// AGENTS.md, "Guides have one shape".
test("the guide map keeps five groups, one plain line per guide and the records out of the sidebar", () => {
  assert.deepEqual(groups.filter(group => !hiddenGroups.has(group)), ["Start","Features","Reference","Examples","Project"]);
  const guidance = readFileSync("AGENTS.md","utf8");
  for (const rule of ["## The site keeps one look and tracks nobody", "## Guides have one shape", "Start, Features, Reference, Examples, Project"])
    assert.ok(guidance.includes(rule), "AGENTS.md states: "+rule);
  const listed = pages.filter(([group]) => !hiddenGroups.has(group));
  for (const [, id, title, , , summary] of listed) {
    assert.ok(title.length <= 32, id+" title is too long for the sidebar");
    assert.ok(summary.length >= 6 && summary.length <= 72 && /[.?]$/.test(summary), id+" needs one short line in the map");
    assert.doesNotMatch(title+" "+summary, /\b(?:P\d\.\d|phase \d|alpha|beta|WIP|TODO)\b/i, id);
  }
  const sidebar = readFileSync(output+"docs/fog/index.html","utf8").split('id="chapters"')[1].split("</nav>")[0];
  assert.equal([...sidebar.matchAll(/<summary>/g)].length, 5);
  for (const [group, id] of pages) assert.equal(sidebar.includes('docs/'+id+'/"'), !hiddenGroups.has(group), id);
  const map = readFileSync(output+"docs/index.html","utf8");
  for (const [, id] of listed) assert.ok(map.includes('href="../docs/'+id+'/"'), id+" is missing from the map");
  // Every record stays reachable: from its index page and from search.
  const records = readFileSync(output+"docs/records/index.html","utf8");
  const search = readFileSync(output+"search.json","utf8");
  for (const [group, id] of pages.filter(page => page[0] === "Engineering record")) {
    assert.ok(records.includes('docs/'+id+'/"'), id);
    assert.ok(search.includes('"docs/'+id+'/#'), id);
  }
  // The API reference is real pages, one per module, made from the headers.
  for (const name of readdirSync("docs/api").filter(file => file.endsWith(".md") && file !== "index.md"))
    assert.match(readFileSync(output+"docs/api-"+name.slice(0,-3)+"/index.html","utf8"), /<h1 id=/, name);
  for (const name of readdirSync("docs/recipes").filter(file => file.endsWith(".md") && file !== "index.md"))
    assert.ok(existsSync(output+"docs/recipe-"+name.slice(0,-3)+"/index.html"), name);
});
test("search engines and assistants can find, read and describe every page", () => {
  const home = readFileSync(output+"index.html","utf8");
  const graph = html => JSON.parse(/<script type="application\/ld\+json">([\s\S]*?)<\/script>/.exec(html)[1])["@graph"];
  const title = /<title>([^<]+)<\/title>/.exec(home)[1];
  const description = /<meta name="description" content="([^"]+)"/.exec(home)[1];
  assert.ok(title.startsWith("RaySynapse") && title.length <= 60, title);
  assert.ok(description.startsWith("RaySynapse is an open-source C++ renderer") && description.length >= 110 && description.length <= 160, description);
  // The page says in plain words what the thing is, and names both platforms.
  assert.match(home, /<p>RaySynapse is an open-source C\+\+ renderer\./);
  for (const word of ["Direct3D 12", "WebGPU", "Windows", "browser", "agents"]) assert.ok(home.includes(word), word);
  assert.equal(home.match(/<h1[ >]/g).length, 1);
  assert.ok(home.includes('<link rel="canonical" href="'+site+'">'));
  assert.ok(home.includes('<meta property="og:url" content="'+site+'">'));
  assert.match(home, /<link rel="alternate" type="text\/plain" href="llms\.txt"/);
  assert.match(home, /<link rel="preload" as="image" href="media\/choir\.webp"[^>]*fetchpriority="high">/);
  const types = new Map(graph(home).map(entry => [entry["@type"], entry]));
  assert.deepEqual([...types.keys()], ["WebSite", "SoftwareSourceCode", "SoftwareApplication"]);
  const version = JSON.parse(readFileSync("package.json","utf8")).version;
  assert.equal(types.get("SoftwareSourceCode").version, version);
  assert.equal(types.get("SoftwareApplication").softwareVersion, version);
  assert.equal(types.get("SoftwareSourceCode").codeRepository, "https://github.com/georgevibing/raysynapse");
  // Every picture is described or marked as decoration, and reserves its space.
  for (const [image] of home.matchAll(/<img\b[^>]*>/g)) {
    assert.match(image, /\balt="/, image);
    assert.match(image, /\bwidth="\d+"/, image);
  }
  const titles = new Set();
  for (const [group, id, name] of [...pages, ["", "", "Guides"]]) {
    const address = id ? "docs/"+id+"/" : "docs/";
    const html = readFileSync(output+address+"index.html","utf8");
    assert.ok(html.includes('<link rel="canonical" href="'+site+address+'">'), address);
    assert.match(html, /<link rel="alternate" type="text\/markdown" href="index\.md"/, address);
    assert.ok(existsSync(output+address+"index.md"), address);
    const text = /<meta name="description" content="([^"]+)"/.exec(html)[1];
    assert.ok(text.length >= 6 && text.length <= 160, address+" description: "+text);
    const page = /<title>([^<]+)<\/title>/.exec(html)[1];
    assert.ok(!titles.has(page), "two pages are titled "+page);
    titles.add(page);
    const [article, crumbs] = graph(html);
    assert.equal(article["@type"], "TechArticle");
    assert.equal(article.url, site+address);
    assert.equal(crumbs.itemListElement.at(-1).item, site+address);
  }
  const robots = readFileSync(output+"robots.txt","utf8");
  assert.match(robots, /^User-agent: \*\nAllow: \/$/m);
  assert.doesNotMatch(robots, /Disallow/);
  assert.ok(robots.includes("Sitemap: "+site+"sitemap.xml") && robots.includes(site+"llms.txt"));
  const listed = [...readFileSync(output+"sitemap.xml","utf8").matchAll(/<loc>([^<]+)<\/loc>/g)].map(match => match[1]);
  assert.equal(new Set(listed).size, listed.length);
  for (const address of [site, site+"docs/", site+"docs/fog/", site+"docs/api-pipeline/", site+"docs/privacy/", site+"night-shift/", site+"viewer/"])
    assert.ok(listed.includes(address), address);
  for (const address of listed) {
    assert.ok(address.startsWith(site), address);
    assert.doesNotMatch(readFileSync(output+address.slice(site.length)+"index.html","utf8"), /content="noindex"/, address);
  }
  const lost = readFileSync(output+"404.html","utf8");
  assert.match(lost, /content="noindex"/);
  assert.match(lost, /href="\/docs\/"/);
  assert.doesNotMatch(lost, /rel="canonical"/);
});
