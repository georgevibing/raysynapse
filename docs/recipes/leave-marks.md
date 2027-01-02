# Leave marks on the ground

Let the ground keep a trail of where the player walked, with `Quality::hostPictures` and `Pipeline::paint`.

Save as `shaders/marks.slang`:

```slang
// hostPicture0 lies over 32 x 32 metres around the origin. Red says how worn the ground is.
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float worn = hostPicture0.Sample(wrap, saturate(i.position.xz / 32. + .5)).r;
    s.color = lerp(s.color, float3(.02, .015, .01), worn * .85);
    s.roughness = lerp(s.roughness, .4, worn);
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit; }
```

Add to `main.cpp`:

```cpp
#include "host/world.hpp"

struct Marks {
    static constexpr int side = 512;      // Texels.
    static constexpr float metres = 32.f; // What they cover.
    std::vector<std::uint8_t> ground = std::vector<std::uint8_t>(side * side);

    static void reserve(raysynapse::gpu::Quality& quality) { // Before the pipeline is made.
        quality.shaders.push_back("marks");
        quality.hostPictures = {{.width = side, .height = side, .format = raysynapse::gpu::Picture::r8}};
    }
    void step(raysynapse::gpu::Pipeline& pipeline, glm::vec3 at, float radius = .25f) {
        const float r = radius / metres * side;
        const glm::vec2 centre = (glm::vec2(at.x, at.z) / metres + .5f) * float(side);
        const glm::ivec2 from = glm::max(glm::ivec2(centre - r), 0), to = glm::min(glm::ivec2(centre + r) + 1, side - 1);
        if (glm::any(glm::greaterThan(from, to))) return; // Outside the picture.
        for (int y = from.y; y <= to.y; ++y)
            for (int x = from.x; x <= to.x; ++x) {
                const float edge = 1.f - glm::distance(glm::vec2(x, y) + .5f, centre) / r;
                auto& worn = ground[std::size_t(y) * side + x];
                worn = std::max(worn, std::uint8_t(glm::clamp(edge * 2.f, 0.f, 1.f) * 255.f));
            }
        const glm::uvec2 size(to - from + 1); // Only the part that changed goes to the graphics card.
        (void)pipeline.paint(0, {unsigned(from.x), unsigned(from.y), size.x, size.y},
                             std::span(ground).subspan(std::size_t(from.y) * side + from.x), side);
    }
};
```

Add `raysynapse_stage_material(game NAME marks SOURCE shaders/marks.slang)` to `CMakeLists.txt`. Call `Marks::reserve(q)` in `prepared()` of `raster.hpp`, after the line that sets `q.shaders`. Give the material of the ground the index of the shader, and call `marks.step(*pipeline, player)` in the update of your game while the player walks.

## What you should see

A dark, slightly glossy trail behind the player that stays when they come back to it. The cost of a frame does not grow with its length.

## Likely mistakes

- **Painting while the renderer draws**, for example from the draw policy: it throws `std::logic_error`. Paint in the update of the game.
- **Losing the trail after a change of quality**: a new `Pipeline` starts with zeros. Paint the whole `ground` again.
- **A trail in the wrong place**: the shader and the game must use the same metres.
