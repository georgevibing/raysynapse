# The Last Coal · Brazier construction

[The mesh source](brazier.hpp) builds an original, static assembly in metres with Y up. It requires GLM and the C++ standard library. The result is one indexed mesh with counterclockwise exterior faces. No model or texture download is required.

## Inspect the assembly

Call `coal::brazier()` once at startup. Inspect the front from approximately (0.71, 0.68, 1.15), looking at (0, 0.39, 0). Move in towards the exposed check near (−0.05, 0.326, 0.131), then orbit past both handles. Look through the openings below the grate and under each foot. Repeat with the fire off so the light cannot conceal a gap. The scene rebuilds from the same seed on launch. Geometry changes require rebuilding the player. To undo a local experiment, restore the changed parameters and rebuild.

- The rolled rim is 624 mm across at its widest nominal section and 322 mm high. Two raised bails enter sockets on opposite sides. Four swept straps carry the dish to feet on level stone. The ash pan sits below 32 air openings.
- Seventeen 14 mm rods run across the pan on 29 mm centres. The crowns sit 260 mm above the floor. Loose charcoal sits on one rod or spans two. Look for an irregular trough between raised carbon lips, ash on the shoulders and broken tips on either end. Look through the gaps to see smaller fragments in the ash pan.
- Two billets sit directly on the rods. A third bridges them. The two bearing patches follow the slope of the upper billet. Each stick has its own seed so editing a coal leaves the wood grain and paving intact.
- The grain bends around a branch collar between two cleft faces and lifted bark. In the burnt areas the distance to neighbouring points around and along the stick shapes the edges of charred plates. The hot fibres sit in these grooves. Look for the forked glowing check in the front stick and the pale flakes on the darker scales.
- Follow the rings around the offset heart of a split end. Saw runout is strongest at the rim. Deep drying checks follow the radial splits. Rounded coal shoulders carry thin, broken flakes of ash.
- The three centre lines and mean radii in `coal::logs` are shared with the fire setup. These low-cost obstacles approximate the exterior. They omit the split facets, bark and individual cracks.
- The pavement uses common boundaries between setts of different lengths. The four supporting stones are flat under the feet. Local low spots expose water 8 mm below the contact plane.

### Follow the heat and water

The [surface shader](coal.slang) shades the hot material only where the interpolated groove is deep enough. A face can share a hot corner with a cold edge. Lighting the entire face leaves a rectangular mark. The shader reads heat and reaction progress 16 mm along the surface normal and 11 mm up. Six moving regions of the fire contribute to light on the grain and rim.

[The fuel source](bed.slang) uses two small areas near the joints. On cutoff the available heat falls over 167 ticks. The rear joint loses its fuel first. The last direct release stays within 29 mm of the log proxy. Rising gases can keep burning above that layer.

The wet film climbs roughly 0.9–2.2 mm above the water plane according to the scanned heights. The normal flattens and the reflection strengthens as the film thickens. Wet stone uses the broad light regions. Standing water also traces the volume and ripples around one impact. The reflected iron uses a profile approximation. Inspect handle reflections and the shoreline separately.

## Water, wood and moving light

The [CC0 surface maps](surfaces/README.md) add rock pits and fir bark. Their colour, roughness, normal, height and occlusion share the same coordinates. The shader adds heat, charring and wetness. Each puddle is a level surface exposed by the low points in the mesh. Orbit until the flame appears in the water. Its reflection follows a second ray through the live gas. A simplified iron profile blocks the ray near the rim. It omits individual straps, rivets and logs. A small drop and the wind perturb the surface normal.

The mesh uses six moving light sources. Each follows the centre of luminous gas in one region above the bed. The shader uses the log segments to estimate shadows. A separate coal term decays after fuel cutoff. The intensities and colour response are approximations for this scene. See [flow and lighting](../../docs/pyro.md).

## Attribute contract

`coal::Vertex` occupies 48 bytes with default GLM packing. The fields are position, unit normal, UV and appearance. Every triangle has one integer material ID in `appearance.w`. For wood sides, UV measures distance around and along the billet in metres. The cut faces use offsets from the growth-ring centre. The floor shader can use world XZ.

| ID | Surface | RGB interpretation |
| --- | --- | --- |
| 0, 1 | Iron, brass | Linear base colour |
| 2, 3, 4 | Bark, cleft wood, end grain | Linear base colour |
| 5, 6, 7 | Char, hot fibre, ash | Linear base colour except for ID 6, whose red channel controls ember strength |
| 8, 9, 10 | Stone, water, mortar | Linear base colour |

## Repeat the CPU checks

After configuring the native example, build the `brazier-tests` target and run `ctest -R brazier-tests --output-on-failure` from its build directory. Use `-C Release` for a multi-configuration build. Alternatively compile [the test](brazier-tests.cpp) directly from the repository root with GLM on your include path.

```sh
mkdir -p out/coal-mesh
g++ -std=c++23 -O2 -I. examples/last-coal/brazier-tests.cpp -o out/coal-mesh/brazier-tests
out/coal-mesh/brazier-tests
```

The test checks bounds, normals, winding relative to the shading normals, material boundaries, ash and ember gradients, and exact repeat construction within a build. It casts vertical rays into the triangles at the four feet, the underside of each loose coal, eleven grate rods per lower log, two crossing contacts and the central air gap. A 33 × 33 grid at 3 mm spacing checks the shoulders around each crossing.

On the revised mesh the Windows and WebAssembly players produced 205,766 vertices and 338,539 triangles. All eleven sampled rods touched each lower log within 0.1 mm. Both central crossing samples measured 0 mm clearance. Of the 82 pieces on the grate, 42 touched one rod and 40 touched two. These checks cover sampled supports. They cannot rule out every intersection or verify the gas grid.

The assembly does not simulate fuel loss, fracture or settling. Review the glowing checks and water edges at close range. Their boundaries can reveal individual triangles. The denser paving stops at the edge of this small set.
