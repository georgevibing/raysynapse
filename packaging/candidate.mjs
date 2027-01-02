// Install the candidate C++ SDK with vcpkg and Conan and build a consumer with each, before anything is published.
//   node packaging/candidate.mjs
// Run it in a C++23 developer shell with Ninja and Conan 2 on PATH and VCPKG_ROOT set to a bootstrapped vcpkg at the
// built-in baseline of the install guide. On Windows it also builds the device module and draws one frame.
// It makes the SDK archive from HEAD, works in out/package-test and writes one log per step there. See docs/releases.md.
import {execFileSync, spawnSync} from "node:child_process";
import {createHash} from "node:crypto";
import {cpSync, mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync} from "node:fs";
import {join, resolve} from "node:path";
import {names, nextNames} from "./names.mjs";

const root = resolve(import.meta.dirname, ".."), work = join(root, "out/package-test"), windows = process.platform === "win32";
const version = JSON.parse(readFileSync(join(root, "ports/raysynapse/vcpkg.json"), "utf8"))["version-semver"];
const sdk = names(version).sdk, at = (...parts) => join(work, ...parts);
if (!process.env.VCPKG_ROOT) throw new Error("Set VCPKG_ROOT to a bootstrapped vcpkg checkout.");
const vcpkg = join(process.env.VCPKG_ROOT, windows ? "vcpkg.exe" : "vcpkg");
const env = {...process.env, CONAN_HOME: at("conan-home")};

let step = 0;
function run(label, command, args, cwd, expect) {
  const log = at(String(++step).padStart(2, "0") + ".log");
  const result = spawnSync(command, args, {cwd, env, encoding: "utf8", maxBuffer: 1 << 28});
  const text = (result.stdout ?? "") + (result.stderr ?? "") + (result.error ? "\n" + result.error.message : "");
  writeFileSync(log, text);
  if (result.status !== 0 || (expect && !text.includes(expect)))
    throw new Error(`${label}: failed${expect ? ` or did not print "${expect}"` : ""}. See ${log}`);
  console.log("ok  " + label);
}
const holds = (dir, text) => readdirSync(dir, {recursive: true}).some(file =>
  /RaySynapseConfig[^/\\]*\.cmake$/.test(file) && readFileSync(join(dir, file), "utf8").includes(text));

// The archive a release attaches, made from this commit, and a copy of the port that names it.
execFileSync(process.execPath, [join(root, "packaging/archive.mjs")], {cwd: root, stdio: "ignore"});
rmSync(work, {recursive: true, force: true});
for (const dir of ["downloads", "sdk", "run"]) mkdirSync(at(dir), {recursive: true});
cpSync(join(root, "out/release", sdk), at("downloads", sdk));
execFileSync("tar", ["-xzf", join("downloads", sdk), "-C", "sdk", "--strip-components=1"], {cwd: work});
cpSync(join(root, "ports"), at("ports"), {recursive: true});
const sha = createHash("sha512").update(readFileSync(at("downloads", sdk))).digest("hex");
const port = readFileSync(at("ports/raysynapse/portfile.cmake"), "utf8").replace(/(SHA512 )[a-f0-9]{128}/, "$1" + sha);
if (!port.includes(sha)) throw new Error("ports/raysynapse/portfile.cmake has no SHA512 line to replace.");
writeFileSync(at("ports/raysynapse/portfile.cmake"), nextNames(port));
console.log(`Candidate ${sdk} from ${execFileSync("git", ["rev-parse", "--short", "HEAD"], {cwd: root, encoding: "utf8"}).trim()}`);

// vcpkg, outside any manifest, with the archive already in the downloads folder. No binary cache: every run builds.
const triplet = windows ? ["--triplet", "x64-windows"] : [];
const install = (spec, prefix) => ["install", spec, ...triplet, "--binarysource=clear", "--overlay-ports=" + at("ports"), "--downloads-root=" + at("downloads"),
  "--x-install-root=" + at(prefix), "--x-buildtrees-root=" + at("buildtrees"), "--x-packages-root=" + at("packages")];
const consume = (prefix, project, ...options) => ["-S", at("sdk/examples", project), "-B", at(prefix + "-build"), "-G", "Ninja",
  "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_TOOLCHAIN_FILE=" + join(process.env.VCPKG_ROOT, "scripts/buildsystems/vcpkg.cmake"),
  "-DVCPKG_INSTALLED_DIR=" + at(prefix), "-DVCPKG_MANIFEST_MODE=OFF", ...triplet.length ? ["-DVCPKG_TARGET_TRIPLET=" + triplet[1]] : [], ...options];
run("vcpkg installs the port from the candidate archive", vcpkg, install("raysynapse", "vcpkg-core"), at("run"), "Using cached " + sdk);
if (!holds(at("vcpkg-core"), `RaySynapse_SDK_VERSION "${version}"`)) throw new Error("The installed package does not report " + version);
run("vcpkg: configure the first frame", "cmake", consume("vcpkg-core", "first-frame", "-DRAYSYNAPSE_USE_PACKAGE=ON"), work);
run("vcpkg: build the first frame", "cmake", ["--build", at("vcpkg-core-build")], work);
run("vcpkg: the first frame prepares a draw", "ctest", ["--test-dir", at("vcpkg-core-build"), "-C", "Release", "-V", "--no-tests=error"], work);
if (windows) {
  run("vcpkg installs the device feature", vcpkg, install("raysynapse[device]", "vcpkg-device"), at("run"), "Using cached " + sdk);
  run("vcpkg: configure the first draw", "cmake", consume("vcpkg-device", "installed"), work);
  run("vcpkg: build the first draw", "cmake", ["--build", at("vcpkg-device-build")], work);
  run("vcpkg: the first draw reaches the GPU", "ctest", ["--test-dir", at("vcpkg-device-build"), "-C", "Release", "-V", "--no-tests=error"], work);
}
// The game modules that need no GPU, with the third-party sources of physics and shaping, and one program that uses
// them all.
const modules = ["sound", "input", "save", "navigation", "physics", "text", "shaping"];
run("vcpkg installs the game modules", vcpkg, install(`raysynapse[${modules}]`, "vcpkg-modules"), at("run"), "Using cached " + sdk);
run("vcpkg: configure a program with every module", "cmake", consume("vcpkg-modules", "../packaging/conan/test_package",
  "-DEXPECTED_VERSION=" + version, "-DEXPECTED_COMPONENTS=" + ["render", ...modules].join(";")), work);
run("vcpkg: build the program with every module", "cmake", ["--build", at("vcpkg-modules-build")], work);
run("vcpkg: run the program with every module", at("vcpkg-modules-build", windows ? "check-sdk.exe" : "check-sdk"), [], work, "RaySynapse SDK check passed");

// Conan, with an empty cache, from the extracted archive. Then the project of the Conan guide, as written there.
const conan = ["-s", "compiler.cppstd=23", "-c", "tools.cmake.cmaketoolchain:generator=Ninja", "--build=missing"];
run("Conan detects a profile", "conan", ["profile", "detect"], at("sdk"));
run("Conan builds and consumes the core", "conan", ["create", "packaging/conan", ...conan], at("sdk"), "RaySynapse SDK check passed");
const options = [...modules, ...windows ? ["device"] : []].flatMap(name => ["-o", `raysynapse/*:${name}=True`]);
run("Conan builds and consumes the game modules" + (windows ? " and the device" : ""), "conan", ["create", "packaging/conan", ...conan, ...options], at("sdk"), "RaySynapse SDK check passed");
const guide = readFileSync(at("sdk/packaging/conan/README.md"), "utf8"), block = kind => guide.split("```" + kind + "\n")[1].split("\n```")[0] + "\n";
mkdirSync(at("conan-project"));
writeFileSync(at("conan-project/conanfile.txt"), block("ini"));
writeFileSync(at("conan-project/CMakeLists.txt"), block("cmake"));
cpSync(at("sdk/examples/first-frame/main.cpp"), at("conan-project/main.cpp"));
run("Conan guide: install", "conan", ["install", ".", "-of", "out/release", ...conan], at("conan-project"));
run("Conan guide: configure", "cmake", ["--preset", "conan-release"], at("conan-project"));
run("Conan guide: build", "cmake", ["--build", "--preset", "conan-release"], at("conan-project"));
run("Conan guide: the first frame prepares a draw", at("conan-project/out/release", windows ? "first-frame.exe" : "first-frame"), [], at("conan-project"), "Opaque draws: 1");
console.log(`The candidate SDK ${version} installs with vcpkg and Conan${windows ? ", with the device module" : ""}.`);
