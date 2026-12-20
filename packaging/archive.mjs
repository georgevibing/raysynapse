// Package only the C++ inputs. The port depends on the archive hash and stays outside it.
import {execFileSync} from "node:child_process";
import {createHash} from "node:crypto";
import {mkdirSync, writeFileSync} from "node:fs";
import {resolve} from "node:path";
import {gzipSync} from "node:zlib";
import {legacySdk, names} from "./names.mjs";

process.chdir(resolve(import.meta.dirname, ".."));
const git = (...args) => execFileSync("git", args, {maxBuffer: 32 * 1024 * 1024});
const args = process.argv.slice(2);
if (args.length > 1 || (args.length && args[0] !== "--index")) {
  console.error("Usage: node packaging/archive.mjs [--index]");
  process.exit(2);
}
const tree = git(...(args.length ? ["write-tree"] : ["rev-parse", "HEAD^{tree}"])).toString().trim();
const read = file => git("show", tree + ":" + file).toString();
const version = JSON.parse(read("ports/raysynapse/vcpkg.json"))["version-semver"];
// The SDK carries the version of the release it ships in.
if ((version !== JSON.parse(read("package.json")).version && version !== legacySdk) ||
    !read("engine/cmake/install.cmake").includes('set(RAYSYNAPSE_PACKAGE_VERSION "' + version + '"') ||
    !read("packaging/conan/conanfile.py").includes('version = "' + version + '"')) {
  throw new Error("Set the release version in package.json, the vcpkg port, CMake and Conan before packaging.");
}
const name = "raysynapse-" + version, file = names(version).sdk;
const archive = gzipSync(git("archive", "--format=tar", "--mtime=2000-01-01T00:00:00Z",
    "--prefix=" + name + "/", tree, "--", "CMakeLists.txt", "LICENSE", "NOTICES.md", "engine",
    "packaging/conan", "examples/first-frame/CMakeLists.txt", "examples/first-frame/main.cpp",
    "examples/installed"), {level: 9});
const digest = name => createHash(name).update(archive).digest("hex");
mkdirSync("out/release", {recursive: true});
writeFileSync("out/release/" + file, archive);
console.log("out/release/" + file, archive.length, "bytes");
console.log("SHA256", digest("sha256"));
console.log("SHA512", digest("sha512"));
