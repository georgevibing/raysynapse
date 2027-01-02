import {test} from "node:test";
import assert from "node:assert/strict";
import {execFileSync} from "node:child_process";
import {existsSync, readFileSync} from "node:fs";
import {dirname, relative, resolve} from "node:path";
import metadata from "../package.json" with {type:"json"};
import viewer from "./viewer.json" with {type:"json"};
import {installs} from "../docs/installs.mjs";
import {channel, label, names, nextNames, npmTag, published} from "./names.mjs";
import {restamp} from "./release.mjs";

const {version, homepage: site} = metadata, repo = metadata.repository.replace(/^github:/, "https://github.com/"), release = repo + "/releases/tag/v" + version;

const read = file => readFileSync(file, "utf8").replaceAll("\r\n","\n");
test("package, clone instructions and hosted pages point to the public project", () => {
  assert.equal(repo, "https://github.com/georgevibing/raysynapse");
  assert.equal(site, "https://raysynapse.com/");
  assert.equal(metadata.bugs, repo+"/issues");
  for (const file of ["docs/examples.md","docs/tour.md"]) {
    assert.ok(read(file).includes(`git clone ${repo}.git\ncd ${metadata.name}\n`),file);
  }
  assert.ok(read("CONTRIBUTING.md").includes(site+"docs/"));
  assert.ok(read("SECURITY.md").includes(repo+"/security/advisories/new"));
});

test("a version belongs to the alpha, beta or stable channel", () => {
  assert.deepEqual(["0.1.0-alpha.4", "0.1.0-beta.1", "0.1.0", "1.2.3"].map(channel), ["alpha", "beta", "stable", "stable"]);
  for (const other of ["0.1.0-cpp.1", "0.1.0-rc.1", "0.1.0-alpha", "0.1.0-alpha.0", "v0.1.0", "0.1", "0.1.0-beta.1.2"]) assert.equal(channel(other), null, other);
  assert.deepEqual([names("0.1.0-beta.2").prerelease, names("0.1.0").prerelease, names("0.1.0").tag], [true, false, "v0.1.0"]);
  const guide = read("docs/releases.md");
  for (const word of ["## Channels", "| Alpha |", "| Beta |", "| Stable |"]) assert.ok(guide.includes(word), word);
});

test("the next version replaces the current one and nothing else", () => {
  assert.deepEqual(["0.1.0-alpha.4", "0.2.0-beta.1", "0.2.0"].map(label), ["Alpha 4", "Beta 1", "0.2.0"]);
  assert.equal(restamp("[![Alpha 4](badge/v0.1.0--alpha.4-preview)](tag/v0.1.0-alpha.4) raysynapse-0.1.0-alpha.4-web.zip 0.1.0-alpha.40 Alpha 41", "0.1.0-alpha.4", "0.1.0-beta.1"),
    "[![Beta 1](badge/v0.1.0--beta.1-preview)](tag/v0.1.0-beta.1) raysynapse-0.1.0-beta.1-web.zip 0.1.0-alpha.40 Alpha 41");
  assert.equal(restamp("raysynapse-0.2.0-sdk.tar.gz v0.2.0. 0.2.0-beta.3 0.2.0--beta.3 0.2.01", "0.2.0", "0.2.1"), "raysynapse-0.2.1-sdk.tar.gz v0.2.1. 0.2.0-beta.3 0.2.0--beta.3 0.2.01");
});

test("the version, release badge, downloads and viewer agree", () => {
  assert.ok(channel(version), version + " is not an alpha, beta or stable version");
  if (process.env.GITHUB_REF_TYPE === "tag") assert.equal(process.env.GITHUB_REF_NAME,"v"+version);
  assert.equal(viewer.version,version);
  assert.match(viewer.sha256,/^[a-f0-9]{64}$/);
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

// One release carries one version. See docs/releases.md#maintain-a-release.
const sdk = JSON.parse(read("ports/raysynapse/vcpkg.json"))["version-semver"];
test("the C++ SDK, its vcpkg port and its Conan recipe carry the release version", () => {
  assert.equal(sdk, version,
    `The vcpkg port is ${sdk} and the release is ${version}. Set one version everywhere.`);
  assert.ok(read("raysynapse/cmake/install.cmake").includes(`set(RAYSYNAPSE_PACKAGE_VERSION "${sdk}"`));
  assert.ok(read("packaging/conan/conanfile.py").includes(`version = "${sdk}"`));
  assert.equal(JSON.parse(read("versions/baseline.json")).default.raysynapse.baseline, sdk);
  const entries = JSON.parse(read("versions/r-/raysynapse.json")).versions;
  assert.equal(entries[0]["version-semver"], sdk);
  // The registry lists released versions only, each once, newest first.
  for (const entry of entries) assert.ok(channel(entry["version-semver"]) && /^[a-f0-9]{40}$/.test(entry["git-tree"]), JSON.stringify(entry));
  assert.equal(new Set(entries.map(entry => entry["version-semver"])).size, entries.length);
});

test("the port, the install guides and the release guide name the same tag and assets", () => {
  const name = names(sdk), download = `${repo}/releases/download/${name.tag}/`;
  const port = read("ports/raysynapse/portfile.cmake"), inPort = text => text.split(sdk).join("${VERSION}");
  assert.ok(port.includes(`URLS "${inPort(download + name.sdk)}"`), "The port downloads " + name.sdk + " from " + name.tag);
  assert.ok(port.includes(`FILENAME "${inPort(name.sdk)}"`));
  const guide = read("docs/distribution.md"), conan = read("packaging/conan/README.md");
  assert.ok(guide.includes(`${repo}/releases/tag/${name.tag}`) && guide.includes(download + name.vcpkg));
  assert.ok(guide.includes(download + name.sdk) && conan.includes(download + name.sdk));
  assert.ok(guide.includes("`raysynapse/" + sdk + "`") && conan.includes("\nraysynapse/" + sdk + "\n"));
  const releases = read("docs/releases.md");
  for (const suffix of ["-web.zip", "-source.zip", "-sdk.tar.gz", "-vcpkg.zip", "-npm.tgz", name.sums]) assert.ok(releases.includes(suffix), suffix);
  for (const step of ["packaging/release.mjs", "packaging/archive.mjs --index", "x-add-version", "packaging/test.cmake", "packaging/candidate.mjs", "make npm BUILD=", "packaging/npm.mjs check"])
    assert.ok(releases.includes(step), "The release checklist names " + step);
  assert.ok(releases.includes("**One release is one version, one annotated `v<version>` tag and one release page.**"), "The release guide states the rule");
  const decisions = read("docs/engineering/decisions.md");
  assert.ok(decisions.includes("\n## One version, one release\n") && decisions.includes("](../releases.md#maintain-a-release)"), "The decision is on record");
  assert.ok(releases.includes("\n## Maintain a release\n") && read("AGENTS.md").includes("](docs/releases.md#maintain-a-release)"), "AGENTS.md leads to the checklist");
});

test("the port and the install guides have the names of the published version", () => {
  const earlier = /(?:\b|-D)(?:ENGINE_|engine(?:_|::|\/))/, old = earlier.test(read(published[0]));
  for (const file of published) {
    assert.equal(earlier.test(read(file)), old, file);
    assert.doesNotMatch(nextNames(read(file)), /(?:\b|-D)(?:ENGINE_|engine(?:_|::|\/))|SOURCE_SUBDIR engine|new names/, file);
  }
  assert.equal(read("docs/distribution.md").includes("the next release has [new names]"), old, "The guide says that the names change");
});

test("the port of a new version offers every module", t => {
  const modules = /MODULES = \(([^)]+)\)/.exec(read("packaging/conan/conanfile.py"))[1].match(/[a-z]+/g);
  const {features} = JSON.parse(read("ports/raysynapse/vcpkg.json")), missing = modules.filter(name => !features[name]);
  assert.ok(modules.includes("device") && modules.includes("sound"));
  const guide = read("docs/distribution.md");
  for (const name of Object.keys(features)) assert.ok(guide.includes("\n| `" + name + "` | "), "The install guide lists " + name);
  // A published port stays as it is. The commit that prepares the next version adds what is new.
  let published;
  try {
    const tree = execFileSync("git", ["rev-parse", "HEAD:ports/raysynapse"], {encoding: "utf8", stdio: ["ignore", "pipe", "ignore"]}).trim();
    published = JSON.parse(read("versions/r-/raysynapse.json")).versions.some(entry => entry["git-tree"] === tree);
  } catch { return t.skip("This is not a checkout."); }
  if (published && missing.length) return t.diagnostic("The next version adds: " + missing.join(", "));
  assert.deepEqual(missing, [], "Give each module a feature in ports/raysynapse/vcpkg.json and portfile.cmake.");
});

test("npm gets the tested file of the release page, with the tag a new project expects", () => {
  assert.equal(names("0.2.0-alpha.1").npm, "raysynapse-0.2.0-alpha.1-npm.tgz");
  // [version, what latest is now] -> tag
  for (const [next, latest, tag] of [["0.2.0-alpha.1", undefined, "latest"], ["0.2.0-alpha.2", "0.2.0-alpha.1", "latest"], ["0.2.0", "0.2.0-beta.1", "latest"],
                                     ["0.3.0-alpha.1", "0.2.0", "alpha"], ["0.3.0-beta.1", "0.2.0", "beta"], ["0.3.0", "0.2.0", "latest"]])
    assert.equal(npmTag(next, latest), tag, next + " after " + latest);
  const workflow = read(".github/workflows/npm.yml"), guide = read("docs/typescript.md");
  for (const part of ["types: [published]", "id-token: write", "gh release download", "packaging/npm.mjs publish", "packaging/npm.mjs check"]) assert.ok(workflow.includes(part), part);
  assert.ok(!/NODE_AUTH_TOKEN|NPM_TOKEN|secrets\./.test(workflow), "The workflow stores no token");
  assert.ok(guide.includes("npm install raysynapse\n") && guide.includes("out/npm/" + names(version).npm));
  assert.ok(read("docs/releases.md").includes("npm trust github raysynapse --file npm.yml --repo georgevibing/raysynapse --allow-publish"));
});

test("the commands on the landing page are those of the guides and name this release", () => {
  const ways = new Map(installs.flatMap(([, , rows]) => rows).map(([name, , lines, , href]) => [name, {lines, href}]));
  assert.deepEqual([...ways.keys()], ["npm", "vcpkg", "Conan"]);
  for (const [name, {lines, href}] of ways) {
    const guide = read(href.startsWith("docs/typescript/") ? "docs/typescript.md" : "docs/distribution.md");
    assert.ok(guide.includes("```sh\n" + lines.join("\n") + "\n```"), name + ": the guide shows other commands");
  }
  // Neither C++ command works from the central registries, so each brings the recipe of this release along.
  for (const name of ["vcpkg", "Conan"]) assert.equal(ways.get(name).lines[0], `git clone --depth 1 -b v${sdk} ${repo}`);
  assert.ok(read(".github/workflows/sdk.yml").includes("docs/installs.mjs"), "The downloads workflow runs them");
});

test("the install guide pins a commit whose registry installs this version", t => {
  const git = (...args) => execFileSync("git", args, {encoding: "utf8", stdio: ["ignore", "pipe", "ignore"]}).trim();
  const guide = read("docs/distribution.md");
  const pin = /"kind": "git",[^}]*?"baseline": "([0-9a-f]{40})"/.exec(guide)?.[1];
  assert.ok(pin, "The install guide names a registry baseline.");
  assert.ok(guide.includes("/commit/" + pin + ")"), "The guide links the commit it pins.");
  let head, registered, pinned;
  try {
    head = git("rev-parse", "HEAD");
    registered = git("log", "-1", "--format=%H", "--", "ports/raysynapse", "versions");
    pinned = {baseline: JSON.parse(git("show", pin + ":versions/baseline.json")),
              versions: JSON.parse(git("show", pin + ":versions/r-/raysynapse.json")), port: git("rev-parse", pin + ":ports/raysynapse")};
  } catch { return t.skip("The pinned commit is not in this checkout."); }
  // A commit cannot name itself. The commit that registers a version is followed by the one that pins it.
  if (registered === head && pin !== head) return t.skip("This commit registers the version. The next one pins it.");
  assert.equal(pinned.baseline.default.raysynapse.baseline, sdk, "Pin the vcpkg registry to the commit that registered " + sdk);
  assert.equal(pinned.versions.versions.find(entry => entry["version-semver"] === sdk)?.["git-tree"], pinned.port);
  assert.equal(pinned.port, git("rev-parse", "HEAD:ports/raysynapse"), "The port changed after the pinned commit.");
});

test("the examples page planet is the exact compiled C++ example", () => {
  const block = read("docs/examples.md").split("```cpp\n")[1]?.split("\n```")[0];
  assert.ok(block && read("examples/first-frame/planet.cpp").startsWith(block + "\n"));
  assert.ok(read("docs/examples.md").includes(site + "viewer/?orrery"));
});

test("front door and contribution links point to real files", () => {
  for (const file of ["README.md","docs/examples.md","docs/tour.md","docs/start.md","CONTRIBUTING.md","CODE_OF_CONDUCT.md","SECURITY.md",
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
  for (const file of ["README.md","docs/start.md"]) {
    const source=read(file);
    assert.ok(source.includes("./dev new ../my-game\ncd ../my-game\n./dev\n"));
    for (const page of ["examples/meridian/windows.png","examples/meridian/web.png","examples/starter/README.md","docs/fit.md","docs/features.md","docs/agents.md"])
      assert(source.includes("("+relative(dirname(file),page).replaceAll("\\","/")) || source.includes('"'+page),file+" missing "+page);
  }
});
