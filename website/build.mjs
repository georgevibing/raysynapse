import {createHash} from "node:crypto";
import {cpSync, copyFileSync, mkdirSync, existsSync, readFileSync, writeFileSync} from "node:fs";
import {execFileSync} from "node:child_process";
import {home} from "./home.mjs";
import {docs} from "./docs.mjs";
import {repo, worlds} from "./layout.mjs";

const output = "out/site";
mkdirSync(output+"/worlds", {recursive:true});
mkdirSync(output+"/viewer", {recursive:true});
cpSync("website/static",output,{recursive:true});
cpSync("website/media",output+"/media",{recursive:true});
for (const [module,file,short] of [
  ["@fontsource-variable/manrope","manrope-latin-wght-normal","manrope"],
  ["@fontsource/ibm-plex-mono","ibm-plex-mono-latin-500-normal","plex"]
]) {
  const pkg = "node_modules/"+module;
  copyFileSync(pkg+"/files/"+file+".woff2",output+"/"+short+".woff2");
  copyFileSync(pkg+"/LICENSE",output+"/"+short+"-license.txt");
}
copyFileSync("LICENSE",output+"/license.txt");
for (const file of ["flight.mjs","flight.wasm"]) copyFileSync("out/flight/"+file,output+"/worlds/"+file);
for (const file of ["render.mjs","pass.wgsl",...worlds.flatMap(([id])=>[id+".mjs",id+".wgsl"])]) {
  copyFileSync("examples/worlds/"+file,output+"/worlds/"+file);
}
const archive = "out/raysynapse-0.1.0-alpha.1-web.zip";
const digest = "dba3776af449d8dabfae2f38653880cdf09f0e3042be3f90b3414f0b9d82a9ed";
const data = existsSync(archive) ? readFileSync(archive) :
    Buffer.from(await (await fetch(repo+"/releases/download/v0.1.0-alpha.1/raysynapse-0.1.0-alpha.1-web.zip")).arrayBuffer());
if (createHash("sha256").update(data).digest("hex") !== digest) throw new Error("Unverified alpha archive");
if (!existsSync(archive)) writeFileSync(archive,data);
if (process.platform === "win32") execFileSync("tar",["-xf",archive,"-C",output+"/viewer"]);
else execFileSync("unzip",["-qo",archive,"-d",output+"/viewer"]);
writeFileSync(output+"/index.html",home());
docs(output);
