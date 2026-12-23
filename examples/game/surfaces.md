# Dress the station

[Build Night Shift](README.md#build-and-play) and look down at the counter. Follow the green marble veins to the brass rim, then turn toward the walnut benches. The floor alternates green marble and pale grey marble. Both render paths use these finishes.

`GAME_SURFACES=ON` uses [four swatches](surfaces.bin). The green marble and the walnut were generated for this project. The pale marble and the brass come from CC0 scans, listed in [sources.json](art/sources.json). The native executable embeds them. The 352,596-byte file contains indexed sRGB colour and nine mip levels per 256 × 256 tile. No image decoder or separate texture download is needed at runtime.

During native [scene assembly](scene.hpp), [surfaces.hpp](surfaces.hpp) replaces seven dedicated colour maps. Existing normal maps, metallic response, roughness and texture indices stay in place. The extension to the platform reuses the floor maps with an 85 cm repeat. Missing and shared colour maps keep their original bindings.

The web build [applies the same colours](bake-surfaces.mjs) to a copy of the pack before linking. That saves downloading seven maps the player would immediately replace. Deploy the player directory as a unit so the preload offsets, maps and scripts agree. A build error about a material or mip means the station layout changed. Check the source pack first. To keep the finishes and apply them at runtime instead, [rebuild with web baking off](measure/README.md#measure-the-first-download).

To compare with the original pack, configure the same build with `-DGAME_SURFACES=OFF` and rebuild. Header-only consumers also keep the originals. The source pack stays intact in all modes.

## Bake your own tiles

Start with a square, evenly lit sRGB image. Give each quadrant an equal share. Put green marble and pale marble across the top, then horizontal walnut grain and brushed brass below. Avoid borders, labels, cast shadows and specular highlights. Use an image you have permission to redistribute.

With Node 24 and FFmpeg on PATH, run from the checkout root. The command replaces the tracked swatches. Use a different output path for a trial.

```sh
node examples/game/surfaces.mjs swatches.png examples/game/surfaces.bin
cmake --build out/game
```

The [baker](surfaces.mjs) crops four pixels from each edge, overlaps opposite edges to soften seams, adjusts the linear colour to the station lighting and averages mips in linear light. It prints a checksum. The shipped file was baked with FFmpeg 8.1. Rebuild `out/game-web` for the browser. The original source atlas is unnecessary for either build.
