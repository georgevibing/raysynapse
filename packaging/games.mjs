// SPDX-License-Identifier: MIT
// Collects the built browser games, worlds and viewers in out/games, one folder each, in the layout that raysynapse.com
// hosts. A folder contains only the files that a player loads and the licences of the code built into it.
//   make games                     builds them all first
//   node packaging/games.mjs       collects what is built already
import {createHash} from "node:crypto";
import {copyFileSync, mkdirSync, existsSync, readFileSync, rmSync, writeFileSync} from "node:fs";
import {execFileSync} from "node:child_process";
import {defaultBasisCacheDir} from "../raysynapse/assets/basis.mjs";
import {copyUpscalingShaders, writeNotices} from "../examples/starter/package.mjs";
import viewer from "./viewer.json" with {type: "json"};

const {version, repository, homepage: site} = JSON.parse(readFileSync("package.json", "utf8"));
const repo = repository.replace(/^github:/, "https://github.com/");
const worlds = ["choir", "heliopause", "meridian", "flats"];
const output = "out/games";
rmSync(output, {recursive:true, force:true});
mkdirSync(output+"/viewer", {recursive:true});
// Copy only player files, never a build tree or a local cache. /viewer/ is the verified release, and /studio/ is built
// from the current source.
for (const [name,route,modules] of [["viewer","studio",["camera.mjs","glb-camera.mjs","import-report.mjs","model-report.mjs","pack-glb.mjs",
                                                      "lobes.mjs","tool-revision.mjs","quality.mjs","upscaling.mjs","studio.mjs","styles.css","viewer-ui.mjs"]],
                                  ["game","night-shift",["game.mjs","input.mjs","station.mjs"]],
                                  ["orbit","tidal-relay",["orbit.mjs"]]]) {
  const src="out/"+name+"-web/player/", dest=output+"/"+route+"/";
  mkdirSync(dest,{recursive:true});
  for (const file of [...modules,name+".js",name+".wasm",name+".data"])
    copyFileSync(src+file,dest+file);
  copyUpscalingShaders(src,dest,{required:name==="viewer"});
  const html=readFileSync(src+"index.html","utf8");
  writeFileSync(dest+"index.html",html.replace("</head>",
    `<meta property="og:image" content="${site}media/share.jpg">
</head>`));
}
// The KTX2 importer needs both decoder files. Clear stale copies on a rebuild without them.
const player = "out/viewer-web/player/";
const decoder = ["basis_transcoder.js", "basis_transcoder.wasm"];
const hasDecoder = decoder.every(file => existsSync(player+file));
if (hasDecoder) mkdirSync(output+"/studio/licenses", {recursive:true});
for (const [file,source] of [
  ...decoder.map(file => [file, player+file]),
  ["licenses/basis-universal-license.txt", defaultBasisCacheDir()+"/LICENSE"],
  ["licenses/zstd-license.txt", "packaging/web/zstd-license.txt"]
]) {
  const dest = output+"/studio/"+file;
  if (hasDecoder) copyFileSync(source,dest);
  else rmSync(dest, {force:true});
}
// The starter template without changes, as ./dev new copies it.
mkdirSync(output+"/starter",{recursive:true});
for (const file of ["host.js","support.js","game.js","game.wasm","game.data"])
  copyFileSync("out/starter-web/player/"+file,output+"/starter/"+file);
copyUpscalingShaders("out/starter-web/player",output+"/starter");
writeFileSync(output+"/starter/index.html",readFileSync("out/starter-web/player/index.html","utf8").replace("</head>",
  `<meta property="og:image" content="${site}media/share.jpg">
</head>`));
// These use the starter's page and script, with their own program and content.
for (const game of ["district","sound-walk","physics-yard","toy-town","first-words"]) {
  mkdirSync(output+"/"+game,{recursive:true});
  for (const file of ["host.js","support.js","game.js","game.wasm","game.data"])
    copyFileSync(`out/${game}-web/player/${file}`,`${output}/${game}/${file}`);
  copyUpscalingShaders(`out/${game}-web/player`,`${output}/${game}`);
  writeFileSync(`${output}/${game}/index.html`,readFileSync(`out/${game}-web/player/index.html`,"utf8").replace("</head>",
    `<meta property="og:image" content="${site}media/share.jpg">
</head>`));
}
// Write the licences of the code and fonts built into each page, as for a packaged game.
// District, Sound Walk, Physics Yard, Toy Town and First Words copy their font from the starter.
for (const [game,title,project,build=game] of [["starter","the RaySynapse starter","examples/starter/template"],
                                    ["district","District","examples/starter/template"],
                                    ["sound-walk","Sound Walk","examples/starter/template"],
                                    ["physics-yard","Physics Yard","examples/starter/template"],
                                    ["toy-town","Toy Town","examples/starter/template"],
                                    ["first-words","First Words","examples/starter/template"],
                                    ["last-coal","The Last Coal","examples/last-coal","coal"],
                                    ["worlds","the RaySynapse worlds","examples/worlds"]]) {
  const unlisted = writeNotices(output+"/"+game,{project,title,web:true,build:"out/"+build+"-web"});
  if (unlisted.length) throw new Error(`The hosted ${game} page has no licence text for ${unlisted.join(", ")}.`);
}
mkdirSync(output+"/last-coal/audio",{recursive:true});
for (const file of ["index.html","player.mjs","sound.mjs",
  "audio/fire.mp3","audio/embers.mp3","audio/wind.mp3","audio/score.mp3","last-coal.js","last-coal.wasm","coal.bin",
  ...["advectMain","divergenceMain","pressureMain","projectMain","lightMain","particleStep","particleKeys","particleHistogram","particlePrefix","particleScatter","particleIndirect",
      "meshVS","meshPS","wetVS","mirrorVS","wetPS","screenVS","compositePS","moteVS","motePS"].map(name=>name+".wgsl")]) {
  copyFileSync("out/coal-web/player/"+file,output+"/last-coal/"+file);
}
mkdirSync(output+"/particle-lab",{recursive:true});
for (const file of ["index.html","editor.mjs","preset.mjs","gpu.mjs","graph.mjs","canvas.mjs","labVertex.wgsl","particleInteract.wgsl","lab.css","lab.js","lab.wasm","particles.mjs",
  ...["Step","Keys","Histogram","Prefix","Scatter","Indirect"].map(name=>"particle"+name+".wgsl")]) {
  const src="out/particle-lab/player/"+file;
  const dest=output+"/particle-lab/"+file;
  if (file==="index.html") {
    writeFileSync(dest,readFileSync(src,"utf8").replaceAll('href="https://raysynapse.com/','href="../'));
  } else copyFileSync(src,dest);
}
for (const id of worlds) mkdirSync(output+"/worlds/"+id, {recursive:true});
for (const file of ["player.mjs","unpack.mjs","pace.mjs","support.js",...worlds.flatMap(id=>["world.js","world.wasm","world.data"].map(name=>id+"/"+name))]) {
  copyFileSync("out/worlds-web/player/"+file,output+"/worlds/"+file);
}
for(const file of ["player.mjs","index.html"]) {
  const path=output+"/last-coal/"+file;
  writeFileSync(path,readFileSync(path,"utf8").replaceAll("https://raysynapse.com/docs/","../docs/")
    .replaceAll('href="https://raysynapse.com/"','href="../"')
    .replaceAll('url("https://raysynapse.com/media/last-coal.webp")','url("../media/last-coal.webp")')
    .replaceAll("https://raysynapse.com/media/last-coal.mp4","../media/last-coal.mp4"));
}
if (viewer.version !== version) throw new Error(`packaging/viewer.json is for version ${viewer.version}, but package.json has ${version}. Both must be equal`);
const filename = `raysynapse-${version}-web.zip`;
const archive = "out/"+filename;
async function download() {
  const url = `${repo}/releases/download/v${version}/${filename}`;
  const response = await fetch(url);
  if (!response.ok) throw new Error(`Could not fetch ${url} (HTTP ${response.status})`);
  return Buffer.from(await response.arrayBuffer());
}
const data = existsSync(archive) ? readFileSync(archive) : await download();
if (createHash("sha256").update(data).digest("hex") !== viewer.sha256) {
  throw new Error(`Checksum mismatch for ${archive}. Verify the archive against the official release.`);
}
if (!existsSync(archive)) writeFileSync(archive,data);
// The tar of Windows reads ZIP files. Use its full path, because a POSIX shell, as make uses, has a different tar first
// in PATH.
if (process.platform === "win32") execFileSync((process.env.SystemRoot ?? "C:\\Windows")+"\\System32\\tar.exe",["-xf",archive,"-C",output+"/viewer"]);
else execFileSync("unzip",["-qo",archive,"-d",output+"/viewer"]);
// Record the commit of the games, so that the site can publish the guides of the same commit.
const built = process.env.GITHUB_SHA ?? execFileSync("git",["rev-parse","HEAD"],{encoding:"utf8"}).trim();
writeFileSync(output+"/games.json",JSON.stringify({version,commit:built})+"\n");
console.log("Collected the games of "+built.slice(0,8)+" in "+output);
