import {execFile, execFileSync} from "node:child_process";
import {existsSync, globSync, readFileSync} from "node:fs";
import {dirname, resolve} from "node:path";
import {promisify} from "node:util";
import {runNodeTests} from "./run-tests.mjs";

process.chdir(resolve(import.meta.dirname, ".."));
const files = existsSync(".git")
  ? execFileSync("git", ["ls-files", "-z", "--", "*.js", "*.mjs", "*.cjs", "*.md"],
      {encoding: "utf8"}).split("\0").filter(Boolean)
  : globSync("**/*.{js,mjs,cjs,md}", {exclude: ["out", "build", "cmake-build-*", "**/node_modules"]});

// Check each file in its own module context without loading any of its imports.
const scripts = files.filter(file => file.endsWith("js"));
const run = promisify(execFile);
for (let i = 0; i < scripts.length; i += 4) {
  await Promise.all(scripts.slice(i, i + 4).map(file =>
    run(process.execPath, ["--check", resolve(file)])));
}

let links = 0;
for (const file of files.filter(file => file.endsWith(".md"))) {
  const prose = readFileSync(file, "utf8").replace(/^```[^]*?^```/gm, "");
  for (const [, href] of prose.matchAll(/\]\(([^\s)]+)\)/g)) {
    if (/^(?:[a-z]+:|#|\/\/)/i.test(href)) continue;
    const target = decodeURIComponent(href.split(/[?#]/)[0]);
    if (!existsSync(resolve(dirname(file), target))) throw new Error(`${file} links to missing ${href}`);
    links++;
  }
}
console.log(`Checked ${scripts.length} JavaScript files and ${links} local Markdown links.`);

const testFiles = ["website/release.test.mjs", "website/llms.test.mjs", "tools/boundary.test.mjs", "tools/digest.test.mjs", "tools/dev.test.mjs", "tools/launcher/launcher.test.mjs", "examples/starter/starter.test.mjs", "examples/starter/reach.test.mjs", "examples/starter/agent.test.mjs", "packages/create-raysynapse/package.test.mjs", "packages/raysynapse/bindings.test.mjs", "packages/raysynapse/native.test.mjs", "packages/raysynapse/presets.test.mjs", "packages/raysynapse/types.test.mjs", "examples/game/input.test.mjs", "examples/game/measure/metrics.test.mjs", "examples/game/measure/probe.test.mjs", "examples/orbit/pace.test.mjs", "tools/particle-batch.test.mjs", "examples/particle-lab/preset.test.mjs", "examples/particle-lab/graph.test.mjs"];
process.exitCode = await runNodeTests(testFiles, { timeoutMs: 600_000 });
