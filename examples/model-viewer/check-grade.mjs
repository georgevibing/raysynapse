import assert from "node:assert/strict";
import {spawnSync} from "node:child_process";

// Exercise the player parser itself. --help exits before creating a device or opening a window.
const viewer = process.argv[2];
function run(args, failure) {
  const result = spawnSync(viewer, [...args, "--help"], {encoding: "utf8", timeout: 5000});
  if (result.error) throw result.error;
  assert.equal(result.status, failure ? 1 : 0, args.join(" ") + " " + result.stderr);
  if (failure) assert.ok(result.stderr.includes(failure), result.stderr);
  else assert.match(result.stdout, /--saturation 0[.][.]2/);
}
run(["--exposure", "-4", "--temperature", "-1", "--contrast", "0.5", "--saturation", "0", "--bloom", "0"]);
run(["--bloom", "0", "--exposure", "4e0", "--temperature", "1.0", "--contrast", "1.8", "--saturation", "2"]);
run(["--exposure", "-1.25e0", "--temperature", "-5e-1", "--contrast", "1.2E+0", "--saturation", "-0.0"]);
for (const [flag, values] of [
  ["--exposure", ["-4.01", "4.01", " 0", "0 ", "+1", "nan", "inf", "0x1p0", "1e", "1e500", "1e-500"]],
  ["--temperature", ["-1.01", "1.01"]], ["--contrast", ["0.49", "1.81", "2.0"]],
  ["--saturation", ["-0.01", "2.01"]], ["--bloom", ["-1", "1.1", "1.0f"]]
]) {
  for (const value of values) run([flag, value], "Invalid " + flag);
  run([flag, ""], "Missing value for " + flag);
  run([flag, "--bloom", "0"], "Invalid " + flag);
}
