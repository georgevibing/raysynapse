// Packs the sources of the C++ SDK. The vcpkg port contains the hash of this archive, so the archive leaves it out.
import {execFileSync} from "node:child_process";
import {createHash} from "node:crypto";
import {mkdirSync, writeFileSync} from "node:fs";
import {resolve} from "node:path";
import {crc32, deflateRawSync} from "node:zlib";
import {names} from "./names.mjs";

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
if (version !== JSON.parse(read("package.json")).version ||
    !read("raysynapse/cmake/install.cmake").includes('set(RAYSYNAPSE_PACKAGE_VERSION "' + version + '"') ||
    !read("packaging/conan/conanfile.py").includes('version = "' + version + '"')) {
  throw new Error("Set the release version in package.json, the vcpkg port, CMake and Conan before packaging.");
}
const name = "raysynapse-" + version, file = names(version).sdk;
// A gzip file with the same bytes on every computer. zlib writes the operating system into the header,
// so the header is written here: no name, no time, best compression, operating system unknown.
function gzip(data) {
  const end = Buffer.alloc(8);
  end.writeUInt32LE(crc32(data), 0);
  end.writeUInt32LE(data.length % 2 ** 32, 4);
  return Buffer.concat([Buffer.from([0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 2, 255]), deflateRawSync(data, {level: 9}), end]);
}
const archive = gzip(git("archive", "--format=tar", "--mtime=2000-01-01T00:00:00Z",
    "--prefix=" + name + "/", tree, "--", "CMakeLists.txt", "LICENSE", "NOTICES.md", "raysynapse",
    "packaging/conan", "examples/first-frame/CMakeLists.txt", "examples/first-frame/main.cpp",
    "examples/installed"));
const digest = name => createHash(name).update(archive).digest("hex");
mkdirSync("out/release", {recursive: true});
writeFileSync("out/release/" + file, archive);
console.log("out/release/" + file, archive.length, "bytes");
console.log("SHA256", digest("sha256"));
console.log("SHA512", digest("sha512"));
