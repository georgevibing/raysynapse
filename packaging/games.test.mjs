// SPDX-License-Identifier: MIT
// Checks out/games, the folder that packaging/games.mjs makes. It needs every browser build: make games.
import {createHash} from "node:crypto";
import {test} from "node:test";
import assert from "node:assert/strict";
import {existsSync, readFileSync, statSync} from "node:fs";
import {defaultBasisCacheDir} from "../raysynapse/assets/basis.mjs";
import {unpack} from "../examples/worlds/unpack.mjs";

const output = "out/games/";
test("Studio can pack a dropped model from the published folder", async () => {
  const {packGlb} = await import("../out/games/studio/pack-glb.mjs");
  const glb = readFileSync("examples/starter/template/levels/yard.glb");
  const {bytes, stats} = await packGlb(glb.buffer.slice(glb.byteOffset, glb.byteOffset+glb.byteLength), {camera:true});
  assert.equal(Buffer.from(bytes).toString("ascii",0,8), "SCENE002");
  assert.ok(stats.triangles > 0 && stats.materials > 0);
});

test("Studio keeps the optional KTX2 decoder and both licence texts together", () => {
  const files = {
    "basis_transcoder.js": "out/viewer-web/player/basis_transcoder.js",
    "basis_transcoder.wasm": "out/viewer-web/player/basis_transcoder.wasm",
    "licenses/basis-universal-license.txt": defaultBasisCacheDir()+"/LICENSE",
    "licenses/zstd-license.txt": "packaging/web/zstd-license.txt",
  };
  const available = existsSync(files["basis_transcoder.js"]) && existsSync(files["basis_transcoder.wasm"]);
  for (const [file,source] of Object.entries(files)) {
    const staged = output+"studio/"+file;
    assert.equal(existsSync(staged), available, file);
    if (available) assert.ok(readFileSync(staged).equals(readFileSync(source)), file);
  }
});

test("the viewer and Studio ship all their modules", () => {
  for (const name of ["camera","import-report","pack-glb","quality","studio","viewer-ui"]) {
    assert.ok(statSync(output+"viewer/"+name+".mjs").size>0, name);
    assert.ok(statSync(output+"studio/"+name+".mjs").size>0, name);
  }
  assert.ok(statSync(output+"studio/glb-camera.mjs").size>0);
  assert.match(readFileSync(output+"studio/index.html","utf8"), /btn-file-camera/);
  for (const file of ["viewer.js","viewer.wasm","viewer.data","styles.css"])
    assert.ok(statSync(output+"studio/"+file).size>0, file);
});

test("both games bring their program and their scripts", () => {
  for (const [page,name] of [["night-shift","game"],["tidal-relay","orbit"]]) {
    const dir=output+page+"/";
    for (const suffix of [".wasm",".js",".mjs",".data"]) assert.ok(statSync(dir+name+suffix).size > 0, name+suffix);
    assert.ok(readFileSync(dir+"index.html","utf8").includes(name+".mjs"));
  }
  for (const file of ["input","station"]) assert.ok(existsSync(output+"night-shift/"+file+".mjs"), file);
});

test("the starter game, District, Sound Walk, Physics Yard, Toy Town and First Words are hosted under their own paths and check the browser first", () => {
  for (const game of ["starter","district","sound-walk","physics-yard","toy-town","first-words"]) {
    for (const file of ["index.html","host.js","support.js","game.js","game.wasm","game.data"])
      assert.ok(statSync(output+game+"/"+file).size > 0, game+"/"+file);
    const page=readFileSync(output+game+"/index.html","utf8");
    assert.match(page,/src="\.\/host\.js"/);
    assert.doesNotMatch(page,/(?:src|href)="\//);
    // Each hosted game carries the licences of what is built into it.
    for (const file of ["NOTICES.txt","RaySynapse.txt","GLM.txt","stb_truetype.txt","Emscripten.txt","Emdawnwebgpu.txt","fonts-OFL.txt"])
      assert.ok(statSync(output+game+"/licenses/"+file).size > 0, game+"/licenses/"+file);
    // A game with sound carries the licences of the two audio decoders, the HRTF data and the speech training data.
    for (const file of ["stb_vorbis.txt","dr_mp3.txt","SADIE-II.txt","speech.txt"])
      assert.equal(existsSync(output+game+"/licenses/"+file), ["starter","sound-walk","first-words"].includes(game), game+"/licenses/"+file);
    assert.equal(existsSync(output+game+"/licenses/JoltPhysics.txt"), game === "physics-yard", game+" Jolt Physics licence");
    assert.equal(existsSync(output+game+"/licenses/Recast.txt"), game === "toy-town", game+" Recast licence");
    const notices=readFileSync(output+game+"/licenses/NOTICES.txt","utf8");
    assert.doesNotMatch(notices,/was not found/);
    // The texture transcoder is optional. Its licence ships exactly when the build has it.
    const transcoder=!/^RAYSYNAPSE_BASIS_TRANSCODER:[^=]*=(?:OFF|FALSE|NO|0)\s*$/im.test(readFileSync("out/"+game+"-web/CMakeCache.txt","utf8"));
    assert.equal(existsSync(output+game+"/licenses/BasisUniversal.txt"),transcoder,game+" Basis Universal licence");
    assert.equal(/Basis Universal/.test(notices),transcoder);
  }
  // The download sizes that the guides state.
  assert.ok(statSync(output+"district/game.data").size < 10*1024*1024);
  assert.ok(statSync(output+"sound-walk/game.data").size < 8*1024*1024);
  assert.ok(statSync(output+"physics-yard/game.data").size < 5*1024*1024);
  assert.ok(statSync(output+"toy-town/game.data").size < 3*1024*1024);
  assert.ok(statSync(output+"first-words/game.data").size < 45*1024*1024);
});
test("the particle editor brings its simulation and its GPU kernels", () => {
  const dir=output+"particle-lab/";
  assert.match(readFileSync(dir+"index.html","utf8"),/href="\.\.\/docs\/particle-lab\/"/);
  for(const name of ["lab.wasm","lab.js","lab.css","editor.mjs","preset.mjs","particles.mjs","gpu.mjs","graph.mjs","canvas.mjs","labVertex.wgsl","particleInteract.wgsl",
    ...["Step","Keys","Histogram","Prefix","Scatter","Indirect"].map(n=>"particle"+n+".wgsl")]) {
    assert.ok(statSync(dir+name).size>0,name);
  }
});

test("The Last Coal brings its shaders, its volume and its licensed sound", () => {
  const player = output+"last-coal/";
  const audio = JSON.parse(readFileSync("examples/last-coal/audio/sources.json","utf8"));
  const sha = path => createHash("sha256").update(readFileSync(path)).digest("hex");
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
});

test("each world is one download within its budget and brings its player", async () => {
  for (const name of ["player.mjs","unpack.mjs","pace.mjs","support.js"]) assert.ok(statSync(output+"worlds/"+name).size>0,name);
  // Download budgets in MiB. Worlds on the landing page have a smaller one than scenes behind their own link.
  for (const [id,limit] of [["choir",25],["heliopause",25],["meridian",25],["flats",40]]) {
    const sizes = ["world.js","world.wasm","world.data"].map(name=>statSync(output+"worlds/"+id+"/"+name).size);
    assert.ok(sizes.every(size=>size>0) && sizes.reduce((sum,size)=>sum+size) < limit*1024*1024,id+" "+sizes);
    const packed = readFileSync(output+"worlds/"+id+"/world.data");
    const whole = await unpack(packed.buffer.slice(packed.byteOffset,packed.byteOffset+packed.length));
    assert.ok(whole.byteLength > packed.length,id);
  }
  for (const file of ["NOTICES.txt","RaySynapse.txt","GLM.txt","BasisUniversal.txt","Emscripten.txt","Emdawnwebgpu.txt"])
    assert.ok(statSync(output+"worlds/licenses/"+file).size > 0,file);
  assert.doesNotMatch(readFileSync(output+"worlds/licenses/NOTICES.txt","utf8"),/was not found/);
});
