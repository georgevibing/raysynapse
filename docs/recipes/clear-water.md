# Water you can see into

Lay a lake over your level that shows its ground, gets darker with depth and foams at the shore. See [the scene behind the surface](../shaders.md#look-behind-the-surface).

Save as `shaders/water.slang`, add "water" to `Quality::shaders`, and `raysynapse_stage_material(game NAME water SOURCE shaders/water.slang VERTEX)` to `CMakeLists.txt`:

```slang
// parameters: x = seconds, y = metres that light gets through the water
float waves(float2 at, float t) { return .12 * sin(at.x * .7 + t * 1.4) + .08 * sin(at.y * 1.1 - t * 1.9); }
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) { v.position.z += waves(i.origin.xz + i.position.xy * float2(1, -1), i.parameters.x); }

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float t = i.parameters.x; float2 at = i.position.xz, way = float2(.8, .6);
    float2 slope = float2(.084 * cos(at.x * .7 + t * 1.4), .088 * cos(at.y * 1.1 - t * 1.9));
    for (float k = 2.6; k < 28; k *= 1.6) { // Ripples that only bend the light, each finer than the last.
        slope += .03 * way * cos(dot(at, way) * k - t * sqrt(9.8 * k));
        way = float2(-.74 * way.x - .67 * way.y, .67 * way.x - .74 * way.y);
    }
    Behind below = behind();
    float3 look = normalize(below.position - i.position), up = normalize(float3(-slope.x, 1, -slope.y));
    s.normal = normalize(up - look * max(0, dot(up, look) - .6 * look.y)); // Far off, no ripple mirrors the ground.
    float lace = saturate(sin(at.x * 21 + slope.y * 45) * sin(at.y * 17 + slope.x * 45) * 1.6);
    float foam = saturate(1.3 - below.depth / .03) + lace * saturate(.9 - below.depth / .16);
    s.color = lerp(float3(.01, .05, .055) * (1 - exp(-below.distance / i.parameters.y)), .7, saturate(foam));
    s.roughness = lerp(.06, .7, saturate(foam));
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    Behind seen = behindAlong(refract(-view, s.normal, 1 / 1.33), 2 * i.parameters.y);
    float3 through = exp(-seen.distance / i.parameters.y * float3(2.6, .8, .6));
    float mirrored = pow(1 - saturate(dot(s.normal, view)), 5), foam = saturate(s.roughness / .7 - .1);
    return lit + seen.color * through * (1 - mirrored) * (1 - foam);
}
```

Add to `main.cpp`:

```cpp
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/stage/stage.hpp>
// `shader` is the place of "water" in Quality::shaders. Call flow() every frame.
struct LakeSurface {
    raysynapse::stage::Model model;
    LakeSurface(raysynapse::stage::Stage& stage, int shader, float level, float side = 60) {
        raysynapse::render::MeshBuilder b;
        const auto water = b.material({.name = "Water", .base = {0, 0, 0, 1}, .blend = true, .shader = shader, .displacement = .2f});
        b.mesh(b.geometry(raysynapse::render::plane(side, side, 200, 200)), water, glm::rotate(glm::mat4(1), -glm::half_pi<float>(), {1, 0, 0}));
        (void)stage.spawn(model = stage.load(b.finish(), "Lake"), glm::translate(glm::mat4(1), {0, level, 0}));
    }
    void flow(raysynapse::stage::Stage& stage, float seconds, float clear = 2.5f) { stage.materials(model)[0].parameters = {seconds, clear, 0, 0}; }
};
```

## What you should see

Ground and legs seen through moving water, bent by the waves, lost in blue-green where it is deep, and a line of foam where it meets the shore.

## Likely mistakes

- **Black water**: nothing lies under it. Give the lake a bed.
- **Dark ground under the water**: `blend` is missing, so the lake throws a shadow on its own bed.
