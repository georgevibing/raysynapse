import {createHash} from "node:crypto";
import {test} from "node:test";
import assert from "node:assert/strict";
import {existsSync, readFileSync, readdirSync, statSync} from "node:fs";
import {spawn} from "node:child_process";
import {once} from "node:events";
import {site, worlds} from "./layout.mjs";
import {validateLlmsSite} from "./docs.mjs";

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
test("the starter game and District are hosted under their own paths and check the browser first", () => {
  for (const game of ["starter","district"]) {
    for (const file of ["index.html","host.js","support.js","game.js","game.wasm","game.data"])
      assert.ok(statSync(output+game+"/"+file).size > 0, game+"/"+file);
    const page=readFileSync(output+game+"/index.html","utf8");
    assert.match(page,/src="\.\/host\.js"/);
    assert.doesNotMatch(page,/(?:src|href)="\//);
    // Each hosted game carries the licences of what is built into it.
    for (const file of ["NOTICES.txt","RaySynapse.txt","GLM.txt","stb_truetype.txt","Emscripten.txt","Emdawnwebgpu.txt","fonts-OFL.txt"])
      assert.ok(statSync(output+game+"/licenses/"+file).size > 0, game+"/licenses/"+file);
    const notices=readFileSync(output+game+"/licenses/NOTICES.txt","utf8");
    assert.doesNotMatch(notices,/was not found/);
    // The texture transcoder is optional. Its licence ships exactly when the build has it.
    const transcoder=!/^ENGINE_BASIS_TRANSCODER:[^=]*=(?:OFF|FALSE|NO|0)\s*$/im.test(readFileSync("out/"+game+"-web/CMakeCache.txt","utf8"));
    assert.equal(existsSync(output+game+"/licenses/BasisUniversal.txt"),transcoder,game+" Basis Universal licence");
    assert.equal(/Basis Universal/.test(notices),transcoder);
  }
  // The download a player waits for. The guides state it.
  assert.ok(statSync(output+"district/game.data").size < 10*1024*1024);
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
  assert.match(readFileSync(player+"sound.mjs","utf8"),/decodeAudioData/);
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
  assert.ok(statSync(player+"last-coal.wasm").size < 512*1024);
  assert.match(readFileSync(player+"player.mjs","utf8"),/\.\.\/media\/last-coal\.mp4/);
  const results = JSON.parse(readFileSync(output+"search.json","utf8"));
  for (const guide of ["last-coal","pyro","gpu-particles","flow","fx-runtime","fire-audio","fire-review","fire-research"]) {
    assert.ok(results.some(([,,url])=>url.startsWith("docs/"+guide+"/")),guide);
  }
});

test("camera loops stay finite and close at every display shape", async () => {
  for (const [id] of worlds) {
    const {camera} = await import("../examples/worlds/"+id+".mjs");
    for (const aspect of [9/19,1,16/9,21/9]) {
      const first = camera(0,aspect);
      for(let i=0;i<=540;i++){
        const {eye,target,fov,speed} = camera(i/30,aspect);
        assert.ok([...eye,...target].every(Number.isFinite) && fov>0 && fov<179 && speed>0);
        assert.ok(Math.hypot(eye[0]-target[0], eye[2]-target[2])>1e-5);
        if(i===540) {
          for(const [a,b] of [[eye,first.eye],[target,first.target]]) {
            assert.ok(a.every((n,j)=>Math.abs(n-b[j])<1e-5),id);
          }
        }
      }
    }
  }
});
test("first visit keeps video and GPU work optional", () => {
  const html = readFileSync(output+"index.html","utf8");
  assert.doesNotMatch(html,/<video[^>]+src=|<script[^>]+src="[^"]*play.mjs/);
  assert.match(html,/preload="none"/);
  assert.ok(statSync(output+"media/share.jpg").size < 300*1024);
  assert.ok(statSync(output+"worlds/flight.wasm").size < 256*1024);
  for(const [id] of worlds) {
    assert.ok(statSync(output+"media/"+id+"-small.webp").size < 225*1024);
    assert.ok(statSync(output+"media/"+id+".webp").size < 650*1024);
  }
  assert.ok(statSync(output+"media/raysynapse.mp4").size < 18*1024*1024);
});

test("solar hardware uses finite, closed sectors with nondegenerate faces", async () => {
  const {foundry} = await import("../examples/worlds/foundry.mjs");
  const {vertices,batches} = foundry();
  assert.ok(vertices.every(Number.isFinite));
  let cursor = 0;
  for (const {start,count,sectors,rotation} of batches) {
    assert.equal(start,cursor);
    assert.ok(count > 0 && count % 3 === 0);
    assert.ok(Number.isInteger(sectors) && sectors > 0);
    // One loop advances five equally spaced sectors on the rotor.
    assert.ok(Number.isInteger(5 * rotation));
    cursor += count;
  }
  assert.equal(cursor * 7,vertices.length);
  for (let i=0;i<vertices.length;i+=21) {
    const [x,y,z,nx,ny,nz,material] = vertices.subarray(i,i+7);
    const [a,b,c] = vertices.subarray(i+7,i+10);
    const [u,v,w] = vertices.subarray(i+14,i+17);
    const area = Math.hypot((b-y)*(w-z)-(c-z)*(v-y),
      (c-z)*(u-x)-(a-x)*(w-z),(a-x)*(v-y)-(b-y)*(u-x));
    assert.ok(area>1e-9 && Math.abs(Math.hypot(nx,ny,nz)-1)<1e-5, "invalid face "+i/21);
    assert.ok(Number.isInteger(material) && material>=0 && material<=6);
  }
});

test("the alternate reel cameras are usable during their shots", async () => {
  for (const [id,variant,start,end] of [
    ["heliopause","clutch",2.8,5.4],["heliopause","dune",0,2.6],
    ["choir",1,7,11],["choir",2,4.7,7.9],["meridian",1,6.84,8.05],["meridian",2,7.9,8.35]
  ]) {
    const {shot} = await import("../examples/worlds/"+id+".mjs");
    for (let sample=0;sample<=120;sample++) {
      const t=start+sample*(end-start)/120;
      const {eye,target,fov,speed}=shot(t,16/9,variant);
      assert.ok([...eye,...target].every(Number.isFinite) && fov>0 && fov<179 && speed>0);
      assert.ok(Math.hypot(eye[0]-target[0], eye[2]-target[2])>1e-5);
    }
  }
});

test("each motion preview is optional and fits its transfer budget", () => {
  const html = readFileSync(output+"index.html","utf8");
  assert.doesNotMatch(html,/-flight\.mp4/);
  assert.match(html,/id="motion"/);
  assert.match(html,/id="moment"/);
  for(const name of ["drift.wgsl","lens.wgsl","foundry.mjs"]) {
    assert.ok(statSync(output+"worlds/"+name).size>0);
  }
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
