import {test} from "node:test";
import assert from "node:assert/strict";
import {existsSync, readFileSync} from "node:fs";
import {resolve, dirname} from "node:path";
import {repo, version, release, site} from "./layout.mjs";
import metadata from "../package.json" with {type:"json"};
import viewer from "./viewer.json" with {type:"json"};
import {home} from "./home.mjs";

const read = file => readFileSync(file, "utf8").replaceAll("\r\n","\n");
test("package, clone instructions and hosted pages point to the public project", () => {
  assert.equal(repo, "https://github.com/georgevibing/raysynapse");
  assert.equal(site, "https://georgevibing.github.io/raysynapse/");
  assert.equal(metadata.bugs, repo+"/issues");
  assert.ok(home().includes(`content="${site}media/share.jpg"`));
  for (const file of ["docs/examples.md","docs/tour.md"]) {
    assert.ok(read(file).includes(`git clone ${repo}.git\ncd ${metadata.name}\n`),file);
  }
  assert.ok(read("CONTRIBUTING.md").includes(site+"docs/"));
  assert.ok(read("SECURITY.md").includes(repo+"/security/advisories/new"));
});

test("alpha versions, release badge, downloads and viewer agree", () => {
  assert.match(version, /^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)-alpha\.[1-9]\d*$/);
  if (process.env.GITHUB_REF_TYPE === "tag") assert.equal(process.env.GITHUB_REF_NAME,"v"+version);
  assert.equal(viewer.version,version);
  assert.match(viewer.sha256,/^[a-f0-9]{64}$/);
  assert.ok(home().includes(release) && home().includes("v"+version));
  for (const file of ["docs/examples.md","docs/build.md","docs/tour.md","docs/releases.md"]) {
    assert.ok(read(file).includes(release),file+" should link the active release");
  }
  assert.ok(read("docs/examples.md").includes("v"+version.replaceAll("-","--")+"-preview-"));
  for (const platform of ["web","source"]) {
    assert.ok(read("docs/build.md").includes(`${repo}/releases/download/v${version}/raysynapse-${version}-${platform}.zip`));
  }
  assert.ok(read("CHANGELOG.md").includes(`## [${version}](${release})`));
  assert.ok(read("CHANGELOG.md").includes(`${repo}/compare/v${version}...HEAD`));
  assert.ok(read("docs/examples.md").includes(site+"viewer/"));
});

test("the examples page planet is the exact compiled C++ example", () => {
  const block = read("docs/examples.md").split("```cpp\n")[1]?.split("\n```")[0];
  assert.ok(block && read("examples/first-frame/planet.cpp").startsWith(block + "\n"));
  assert.ok(read("docs/examples.md").includes(site + "viewer/?orrery"));
});

test("front door and contribution links point to real files", () => {
  for (const file of ["README.md","docs/examples.md","docs/tour.md","website/guides/start.md","CONTRIBUTING.md","CODE_OF_CONDUCT.md","SECURITY.md",
                      "docs/build.md","docs/releases.md","docs/many-lights.md"]) {
    const markdown = read(file);
    const links = markdown.matchAll(/\]\(([^)]+)\)/g);
    const images = markdown.matchAll(/<img\b[^>]*?\bsrc=["']([^"']+)["']/gi);
    for (const [,url] of [...links, ...images]) {
      if (/^(https?:|mailto:|#)/.test(url)) continue;
      const path=resolve(dirname(file),url.split("#")[0]);
      assert.ok(existsSync(path),file+" links to missing "+url);
    }
  }
});

test("home pages show the stock game, three commands and four routes", () => {
  for (const file of ["README.md","website/guides/start.md"]) {
    const source=read(file);
    assert.ok(source.includes("./dev new ../my-game\ncd ../my-game\n./dev\n"));
    for (const page of ["examples/meridian/windows.png","examples/meridian/web.png","examples/starter/README.md","docs/fit.md","docs/features.md","docs/agents.md"])
      assert(source.includes(page),file+" missing "+page);
  }
  assert(home().includes('media/meridian-webgpu.png'));
});
