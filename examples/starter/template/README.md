# Your game

Run it.

```sh
node run.mjs          # Windows
node run.mjs --web    # Browser, on Windows, macOS or Linux
```

Move with WASD or the arrow keys. Press 1, 2 or 3 for the standard, toon and dissolve looks. Backtick flies the camera with WASD, Q, E and dragging. Press it again to return. Escape closes the Windows player.

## Make it yours

| Change | Where |
| --- | --- |
| Rules, camera, light and text | [main.cpp](main.cpp) |
| Animation | `model.play("walk")` in [main.cpp](main.cpp) loops the first clip whose name contains that word |
| Models | Put `.glb` files in [models](models), delete `robot.glb` and run again. The first by name is the player |
| Surface shaders | [shaders](shaders), then the name in `CMakeLists.txt` and in `Quality::shaders` |
| Fonts | [fonts](fonts), then the file name in `main.cpp` |
| Keys, window and loading | [host](host) |
| Title and the path to RaySynapse | `raysynapse.json` |

Each model is scaled so its longest side is 1.6 m. The player uses clips named like `Walk` and `Idle`, or the first clip in the file. The build prints the names it found. Export walks in place, without forward movement.

`NotoSansCJK-sample.ttf` holds only the characters of the sample greetings. Replace it with a full font before writing your own Japanese, Chinese or Korean text. Missing characters show as a box.

## Switch quality during play

Set `switchQuality` to `true` in [raster.hpp](raster.hpp) and rerun either command above. Walk with WASD and press **Enter** to go from one sample per pixel and a 512 × 512 shadow map to 4× MSAA and a 2048 × 2048 map. Look at the moving silhouette and its shadow. Press **Enter** again to return.

Both settings use the same device and reserve extra GPU memory at startup. If the player cannot allocate it, set `switchQuality` back to `false` and rebuild. This restores the original single profile with one sample per pixel and a 2048 × 2048 shadow map.

## If something stops

- **A tool is missing.** The message names it and how to install it. Windows needs Node.js 24 and Visual Studio 2022 or newer with Desktop development with C++. The browser build needs Node.js 24, CMake, Ninja and Emscripten.
- **A model is rejected.** A failed model import keeps the last working player. Fix the file named in the message or move it outside `models/` and run again. Check the printed clips too. An accepted still model can replace animation.
- **The folders moved.** Correct `root` in `raysynapse.json`.
- **A build is interrupted.** Keep the last working player. If the error names a backup folder, recover those files first. Retry with one build at a time per target.

The fonts are Noto Sans under the [SIL Open Font License](fonts/OFL.txt). The robot and the shaders are MIT. Both are yours to replace.
