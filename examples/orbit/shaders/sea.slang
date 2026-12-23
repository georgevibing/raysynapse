// SPDX-License-Identifier: MIT
// The water of the lagoon, shared by everything in it. World y = 0 is the calm surface.
static const float3 ABSORB = float3(.95, .110, .120); // Lost per unit of path: red first.
static const float3 GLOW = float3(.0006, .040, .046); // Light the water itself sends back.
static const float DEEPEST = 3; // Units of depth in the green channel of the shore map.

float square1(float x) { return x * x; }

// Two copies of one caustic net drift through each other. Lines bend, meet and part, and light
// gathers where they cross, as on a real sea floor.
float caustics(float2 p, float time) {
    float2 a = p * .088 + float2(.009, .014) * time;
    float2 b = p.yx * .113 + float2(-.013, .008) * time + .37;
    float2 bend = float2(sin(p.y * .9 + time * .7), cos(p.x * .8 - time * .6)) * .014;
    float u = orm.Sample(wrap, a + bend).b, v = orm.Sample(wrap, b - bend).b;
    return saturate(.75 * max(u, v) + .5 * u * v);
}
