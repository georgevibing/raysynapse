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

## If something stops

- **A tool is missing.** The message names it and how to install it. Windows needs Node.js 24 and Visual Studio 2022 or newer with Desktop development with C++. The browser build needs Node.js 24, CMake, Ninja and Emscripten.
- **A model is rejected.** The message names the file and what to change in the export. Move the file out of `models/` to build without it.
- **The folders moved.** Correct `root` in `raysynapse.json`.
- **The build folder is confused.** Delete `out/` and run again.

The fonts are Noto Sans under the [SIL Open Font License](fonts/OFL.txt). The robot and the shaders are MIT. Both are yours to replace.
