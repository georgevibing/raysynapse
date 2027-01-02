# Release packaging

These scripts make the files a release attaches. The procedure is [Maintain a release](../docs/releases.md#maintain-a-release). There is one version, one tag and one release page for the renderer, the viewer and the C++ SDK.

| Script | What it does |
| --- | --- |
| [names.mjs](names.mjs) | Names the tag and each file of a version. Scripts, workflows and the release test use it |
| [release.mjs](release.mjs) | `version <version>` writes the next version in every file that names the current release. `web <viewer build>` makes the web ZIP and prints its SHA-256. `<viewer build>` alone makes every file and `SHA256SUMS.txt` in `out/release` from a clean commit |
| [archive.mjs](archive.mjs) | Makes the SDK archive from `HEAD`, or from staged files with `--index`, and prints the SHA-512 for the port. The bytes are the same on Windows and Linux |
| [candidate.mjs](candidate.mjs) | Installs the SDK archive of `HEAD` with vcpkg and Conan and builds a consumer with each, with the device module on Windows. Needs Conan 2, Ninja and `VCPKG_ROOT` |
| [examples.mjs](examples.mjs) | Makes the two vcpkg projects from the [install guide](../docs/distribution.md), pinned to `HEAD` |
| [test.cmake](test.cmake) | Installs the SDK, moves it and builds a separate project. A missing device must be refused by name |
| [native.cmake](native.cmake) | Checks CPU, Direct3D 12 and Vulkan consumers from source and a moved installation without Node.js or Python |

## Check the Windows native consumers

Use an x64 Visual Studio developer PowerShell with CMake 3.28+, Ninja, GLM and Slang. From the repository root, build a Release SDK with the default install layout. Point `glm_DIR` at the directory containing `glmConfig.cmake` and `glm` at the matching source tree. Put `slangc` on PATH for the first command.

```powershell
cmake -S raysynapse -B out/native-sdk -G Ninja -DCMAKE_BUILD_TYPE=Release -DRAYSYNAPSE_BUILD_DEVICE=ON -DBUILD_TESTING=OFF -DRAYSYNAPSE_BUILD_SAMPLE=OFF -DRAYSYNAPSE_INSTALL=ON -Dglm_DIR=C:/deps/share/glm
cmake --build out/native-sdk
cmake -Dproducer=out/native-sdk -Dglm=out/core/_deps/glm-src -P packaging/native.cmake
```

The check restricts PATH in its own process. It copies only the engine and consumer sources, moves the SDK and builds the same programs both ways. Only the device build from source receives the shader compiler. Expect `Opaque draws: 1` twice and identical staged forward and HUD shaders. Inspect `commands.txt`, `deps.txt` and `imports.txt` in the four printed build directories for unexpected tools, includes or libraries.

For Vulkan, use a second build directory throughout, add `-DRAYSYNAPSE_VULKAN=ON` to the configure command and install Vulkan headers and the loader library. The check reuses the locations found when building the SDK. It compares SPIR-V on Vulkan and DXIL on D3D12.

To exercise hardware on Windows, add `-Dhardware=ON` before `-P`. This runs both first draws with the restricted PATH and compares the two [triangle images](../examples/installed/README.md#windows-d3d12) byte for byte. Check the printed adapter name and inspect the images under `dx-source` and `dx-sdk` or `vk-source` and `vk-sdk`. If the device component or a shader is missing, rebuild the default SDK target with the options above and repeat in a fresh directory.

## What each file holds

- **Web ZIP.** The built model viewer, its local server, `NOTICES.md`, the asset credits and the licence of each library built in. The [Zstandard licence](web/zstd-license.txt) is kept here because the prebuilt Basis Universal transcoder contains that decoder. The other texts come from the viewer build and the Emscripten SDK.
- **Source ZIP.** The repository at the commit, as `git archive` gives it. `tools/revision.txt` names the commit.
- **SDK archive.** `raysynapse/`, the root CMake file, the licence and notices, the [Conan recipe](conan/README.md) and two small examples. No game content, browser player or compiler. The vcpkg port stays outside because it holds the hash of this archive.
- **vcpkg ZIP.** A CPU project and a device project with both manifests. The registry `baseline` is the release commit.

The ZIP files have the same bytes on every computer: sorted paths, one fixed time and no local attributes. Building the same commit and viewer twice gives the same hashes.

## The vcpkg registry

This repository is its own [Git registry](https://learn.microsoft.com/en-us/vcpkg/consume/git-registries). [ports/raysynapse](../ports/raysynapse) is the port and [versions](../versions) lists each published version with the Git tree of its port. Between releases both stay as the last release left them, so the registry at any commit of `main` installs a published version. Change them only in a release commit. An entry that was published is never edited or removed.

CI makes the SDK archive from every commit and installs it with vcpkg and Conan on Linux, in the job **Install the candidate C++ SDK with vcpkg and Conan**. Between releases the port still names the published archive, so the job tests a copy of the port that names the new one.

## When a check fails

Keep the failed result. Fix the source, make a new commit and repeat the checks. If a published install fails, leave the published files alone, keep the previous working pin in the guide and ship a new version or port revision.
