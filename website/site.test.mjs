import {test} from "node:test";
import assert from "node:assert/strict";
import {existsSync, readFileSync, readdirSync, statSync} from "node:fs";
import {site, worlds} from "./layout.mjs";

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
    assert.ok(html.includes(`content="${site}media/share.jpg"`),file);
    for (const [,url] of html.matchAll(/(?:href|src)="([^"]+)"/g)) links.push([file,url]);
  }
  for(const [,,url] of JSON.parse(readFileSync(output+"search.json","utf8"))) links.push(["index.html",url]);
  for (const [file, link] of links) {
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
