# Select lights for one pixel

Which of 64 point lights could reach a surface four metres in front of the camera? This CPU example reads the masks built by [`lights::Set`](../../raysynapse/render/lights.hpp) and checks the original source IDs in order.

From the repository root, use CMake 3.28 or newer, Ninja and a C++23 compiler. On Windows, use a Visual Studio developer shell. CMake fetches GLM on first use.

```sh
cmake -S examples/light-selection -B out/light-selection -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/light-selection
./out/light-selection/light-selection
```

Expect three lines and exit code zero.

```text
Tiled IDs     7 23 42
Clustered IDs 7 42
Overflow      64 IDs in source order
```

1. **Tiled** picks three lights that overlap the centre tile. Their IDs are zero-based indices into `sources`.
2. **Clustered** intersects that tile with the surface's depth slice. Light 23 is twelve metres away and has a range of only 25 cm.
3. **Overflow** sets `maxPerTile` to two. The limit applies before depth filtering. The tile now requires an exhaustive scan of all 64 lights. [The example](main.cpp) checks every ID, so a truncated list fails even in Release builds.

In your own scene, inspect `set.stats().overflow` and raise `maxPerTile` or reduce overlap if many tiles overflow. Rebuild the set when the view or lights change. The reader here covers a single sample and the primary grid. These are conservative candidates. The example performs no shading, shadow tests or GPU timing.
