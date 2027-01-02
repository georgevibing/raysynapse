# A native Vulkan frame

This native Vulkan [host](main.cpp) draws [Pocket Cosmos](../model-viewer/orrery.hpp). Look for a blue globe in a brass ring on a stand. The default forward check uses the fixed camera from the [first-frame check](../first-frame/planet.cpp) and exits after 120 draws. Enable the [photometric viewer](#photometric-viewer) for orbit, free flight and shadows.

The [example build](CMakeLists.txt) sets `RAYSYNAPSE_VULKAN=ON` for you (legacy alias `RAYSYNAPSE_EXPERIMENTAL_VULKAN=ON` stays compatible). In your own C++ project [select Vulkan](../../raysynapse/device/README.md#try-vulkan) in a separate native build directory. Windows hardware checks used an RTX 4090 for SDR presentation and offscreen runs. Linux checks used an offscreen software adapter under WSL (Mesa llvmpipe). Physical Linux GPUs, physical HDR displays, Android APK builds and phone runs still need verification. See [device coverage](../../docs/devices.md#where-it-runs).

## Desktop

From the checkout root, use a C++23 compiler, CMake 3.28 or newer, Ninja, a Vulkan SDK, a Vulkan 1.1 GPU and `slangc` on PATH. The window needs [SDL3](https://wiki.libsdl.org/SDL3/README-cmake) 3.2 or newer with Vulkan support. CMake can use an installed SDL3 package or a local source tree supplied with `-DVULKAN_SDL_ROOT=/path/to/SDL`. Only the host links SDL.

```sh
cmake -S examples/vulkan -B out/vulkan-frame -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/vulkan-frame --target vulkan-frame
out/vulkan-frame/vulkan-frame 120 out/vulkan-frame/frame.png
```

On Linux x86-64, run from a graphical session. Use `SDL_VIDEO_DRIVER=wayland` or `SDL_VIDEO_DRIVER=x11` before the executable to check a particular display server. On Windows, use a Visual Studio developer shell and add `.exe`. The two optional arguments are a draw count from 1 to 3600 and a final PNG path. Closing the window early skips the capture.

To test shader loading and drawing on a desktop GPU without a display server or SDL, run the same source offscreen. Invoke it by path so it can find its sibling `shaders` directory.

```sh
cmake -S examples/vulkan -B out/vk-host -G Ninja -DCMAKE_BUILD_TYPE=Release -DVULKAN_OFFSCREEN=ON
cmake --build out/vk-host --target vulkan-frame
mkdir -p out/vk-proof
out/vk-host/vulkan-frame 3 out/vk-proof/orrery.png
```

The default rejects a CPU-only Vulkan installation. For a diagnostic on a machine with a CPU implementation such as Mesa Lavapipe, pass `--software` first in the offscreen build. This explicitly selects a CPU adapter and fails if none is present. Use it to check startup and image output only. Display support and GPU performance need a separate hardware run.

```sh
out/vk-host/vulkan-frame --software 1 out/vk-proof/orrery-cpu.png
```

On Mesa 22.2.5 llvmpipe the renderer logs a warning and disables anisotropic filtering. This driver can fill transparent holes when gathering texture samples. The workaround requires Vulkan 1.2 or newer headers to read the driver version. Expect some differences in texture filtering and shadow edges compared with a GPU.

## Photometric viewer

The [optional viewer](physical.hpp) uses the [model viewer's camera, lights and shadow fit](../model-viewer/scene_view.hpp) with the stock raster `gpu::Pipeline`. It opens an interactive SDL window. Supply a draw count for a finite window check.

```sh
cmake -S examples/vulkan -B out/vk-view -G Ninja -DCMAKE_BUILD_TYPE=Release -DVULKAN_PHYSICAL=ON
cmake --build out/vk-view --target vulkan-frame
out/vk-view/vulkan-frame
```

| Action | Mouse and keyboard | Touch |
|---|---|---|
| Orbit or look around in flight | Drag with the left button | Drag from the centre |
| Toggle free flight | Backtick | Tap the upper left corner |
| Zoom | Mouse wheel | Drag vertically from the right edge |
| Fly | WASD, Q down, E up, left Shift faster, left Ctrl slower | Drag up or down from the right edge and hold |
| Move the light | Drag with the right button | — |
| Reset the view or quit | R or Escape | — |

Press **1** to request low quality or **2** for standard. Both render one sample per pixel at the drawable size. Low uses a 256-pixel shadow map and caps the host at 30 frames per second. Standard uses 512 pixels and a cap of 60. These caps are provisional. A profile change can pause while the renderer replaces images. Check the log for the active shadow size.

For reproducible stills, build without SDL and select the profile at startup. The offscreen path runs without pacing. On a CPU-only installation, put `--software` before `--low` or the draw count.

```sh
cmake -S examples/vulkan -B out/vk-photo -G Ninja -DCMAKE_BUILD_TYPE=Release -DVULKAN_PHYSICAL=ON -DVULKAN_OFFSCREEN=ON
cmake --build out/vk-photo --target vulkan-frame
out/vk-photo/vulkan-frame 1 out/vk-photo/standard.png
out/vk-photo/vulkan-frame --low 1 out/vk-photo/low.png
```

## Android

This is a debug APK recipe for arm64-v8a with [Android 10 or later and a Vulkan 1.1 GPU](https://developer.android.com/games/develop/vulkan/native-engine-support). The renderer also checks the physical device at startup. Use a local [SDL 3.2.28 source tree](https://github.com/libsdl-org/SDL/tree/release-3.2.28/android-project), its matching Java activity, JDK 17, Android SDK 35, [NDK r29](https://github.com/android/ndk/releases/tag/r29) and platform tools. Put host CMake 3.28–3.31, Ninja and `slangc` on PATH and set `ANDROID_HOME` to the SDK.

Use the [pinned Gradle setup](android.gradle) with NDK `29.0.14206865`. The console uses floating-point `std::from_chars`, which requires a [recent libc++](https://libcxx.llvm.org/Status/Cxx17.html). Thermal status is optional on API 29. No Android toolchain is exercised in the main test host, so verify the APK build and runtime on a physical phone before relying on this Android recipe.

In a POSIX shell at the checkout root, [prepare a fresh copy](android.cmake) of the [SDL Android project](https://wiki.libsdl.org/SDL3/README-android). Only the copy gets the example's [Gradle file](android.gradle) and a manifest requiring Vulkan 1.1. Use a new empty directory each time.

```sh
export RAYSYNAPSE_ROOT="$PWD"
export SDL_ROOT=/absolute/path/to/SDL-release-3.2.28
export RS_CMAKE_VERSION="$(cmake --version | awk 'NR == 1 {print $3}')"
mkdir -p out
android_dir="$(mktemp -d "$PWD/out/vulkan-android.XXXXXX")"
cmake "-DDESTINATION=$android_dir" -P examples/vulkan/android.cmake
cd "$android_dir"
sh gradlew :app:assembleDebug
unzip -l app/build/outputs/apk/debug/app-debug.apk | grep -E 'lib(SDL3|main).so|forward-(vs|ps).spv'
```

Check for both native libraries and both shaders. With one test phone connected and USB debugging enabled, run the following from the same directory.

```sh
sh gradlew :app:installDebug
adb shell am start -n org.raysynapse.frame/org.libsdl.app.SDLActivity
adb logcat -d | grep 'Vulkan adapter\|Vulkan frame failed'
```

CMake builds `libmain.so` and stages `forward-vs.spv` and `forward-ps.spv` under `assets/shaders`. The app reads `assets/shaders.list` through [SDL](https://wiki.libsdl.org/SDL3/SDL_IOFromFile) and refreshes the regular files in its private `files/vulkan-frame/shaders-0` cache. On upgrade it removes obsolete regular files from its previous manifest. If the cache contains unrecognized files or links, the app leaves it alone and uses a separate numbered directory. No model download or shared storage is needed.

For the interactive version, add `-Pphysical=true` to **both** Gradle commands. Verify the packaged names and files from the same directory.

```sh
apk=app/build/outputs/apk/debug/app-debug.apk
unzip -p "$apk" assets/shaders.list
unzip -l "$apk" | grep 'assets/shaders/'
```

Expect six SPIR-V files for the light, scene and resolve passes. The example pairs the pipeline's stock vertex programs with the matching physical fragment programs. To include optional groups, stage them on `main` in [CMakeLists.txt](CMakeLists.txt). For example, `raysynapse_stage_hud(main)` adds two programs. Enabling a feature at runtime still requires its normal C++ settings.

For Vulkan targets, `raysynapse_stage_shaders` sets the target property `RAYSYNAPSE_SHADER_MANIFEST` to a generated build file with one absolute input path per line. This includes deferred camera variants and material markers such as `-solid.txt`. Keep that file private. The [APK copier](copy-shaders.cmake) uses those paths in staging order, so the last copy of a name wins. It packages only the files and a list of their names. Reserve the generated Android assets directory for this step. If an input is missing, rebuild the shader group named by its path, then rerun the Gradle build.

On API 30 and newer, the [host](thermal.hpp) checks the [Android thermal status](https://developer.android.com/ndk/reference/group/thermal) once per second while drawing. Moderate throttling or worse limits the interactive viewer to low. After 30 seconds reporting no throttling it restores the requested profile. If the manager is unavailable, the selected profile stays active. An unknown reading during a limit delays recovery. Verify transitions and sustained frame pacing on a phone before relying on these settings.

## Check the result

The log names the actual adapter. The window build also names the SDL video driver. [SDL supplies the instance extensions](https://wiki.libsdl.org/SDL3/SDL_Vulkan_GetInstanceExtensions) and [creates the surface](https://wiki.libsdl.org/SDL3/SDL_Vulkan_CreateSurface). The renderer calls the supplied destroy function before the host closes the window. The host updates the pixel dimensions on resize.

An [SDL event watch](https://wiki.libsdl.org/SDL3/SDL_AddEventWatch) records a pause even if the event loop blocks until resume. On the next poll the render thread releases the stale device, clears touch and movement input and waits for a live foreground window. A lost surface triggers one recreation attempt. A second loss before a successful submission ends the check with the driver error.

To simulate pause, rapid resume, termination and the retry limit without a phone or GPU, use the desktop SDL build configured above.

```sh
cmake --build out/vulkan-frame --target vulkan-lifecycle-tests
out/vulkan-frame/vulkan-lifecycle-tests
```

When Android rotates an identity swapchain, a repeated `VK_SUBOPTIMAL_KHR` triggers a surface check before acquiring the next image. An unchanged rotation and extent can reuse the swapchain while identity and transfer support remain available. Out-of-date images still force recreation. Check both portrait and landscape on a phone.

A PNG records the source image before presentation. Check the physical display separately, including resize, rotation and a trip to the home screen. Physical Linux GPUs, Linux window systems, physical HDR displays, Android packaging, phone lifecycle and sustained performance still need real-device checks. See the [device guide](../../raysynapse/device/README.md#try-vulkan) for native Vulkan limits and fallbacks.

If SDL cannot create a surface, verify the video driver and Vulkan window support. A GPU must support a graphics and compute queue and the window must accept an RGBA8 or BGRA8 blit. For a missing shader, rebuild the target and check the matching files beside the executable or inside the APK. If the driver repeatedly loses the surface, relaunch the check and record the log.
