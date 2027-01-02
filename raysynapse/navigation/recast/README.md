# Recast, changed

The voxels, regions and polygons of [`RaySynapse::navigation`](../../../docs/navigation.md) come from [Recast Navigation](https://github.com/recastnavigation/recastnavigation), `Recast/` only, at commit `9f4ce64458dfae86e1239c525ddc219c4e9e06f1` (zlib licence, [License.txt](License.txt)). This is not the original software. Every file says so in its first line, and each change in a function has a `RaySynapse:` comment or is listed here. `RecastLayers.cpp` is left out.

Tiles, queries, paths, crowds and files are our own code in the folder above.

| Change | Why |
| --- | --- |
| Everything is in the namespace `raysynapse::navigation::recast`, and the allocation operators are outside it | A game can link the original too |
| Upstream pull requests 853 and 854, which were open when we took the copy | Outlines and joined polygons ignored heights, so that stairs and ramps got spikes. Corners that carry a height on the border of a tile are kept |
| Upstream pull request 855, open as well | Triangles of the height mesh could overlap |
| `rcBuildLayerRegions` has room for as many rows as the fullest one has spans | It wrote past its buffer when a tile had several floors (upstream issue 317) |
| A region number that reaches the border bit is an error | It was taken for the border, and ground vanished |
| Only islands that are small as a whole are dropped | A narrow door or a strip of mud is small and has ground beside it |
| `compareHoles` and `compareDiagDist` order equal entries by their number | `qsort` orders equal ones differently on each platform |
| The search for a hole's bridge tests the corner it means | It used the wrong index, so some holes were not joined |
| A hole that cannot be joined is an error | One could walk through a wall. The builder draws the outline of that tile again without simplifying it |
| `rcBuildContours` has a limit of its own for heights, `maxErrorHeight` | The same number limited the outline and the height |

Built with `RC_DISABLE_ASSERTS` and without fused multiplications, so that every platform makes the same ground. To take a newer version, apply these changes to it and run `raysynapse-navigation-tests`: the sum of its ground must stay, or the version in `tile.hpp` must go up, since baked files are then old.
