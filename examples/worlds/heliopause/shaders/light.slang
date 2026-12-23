// SPDX-License-Identifier: MIT
// Shared by the shaders of Heliopause.
static const float LOOP = 18, AXIS = .369; // See axis in ../timeline.hpp.

// Towards the light on the land, as in scene.hpp. It stands a little higher than the sun seems to.
static const float RISE = .17;
float3 lightWay() { return float3(-sin(AXIS) * cos(RISE), sin(RISE), -cos(AXIS) * cos(RISE)); }

float hash(float2 p) {
    float3 q = frac(float3(p.xyx) * .1031);
    q += dot(q, q.yzx + 33.33);
    return frac((q.x + q.y) * q.z);
}
float noise(float2 p) {
    float2 i = floor(p), f = p - i;
    f = f * f * (3 - 2 * f);
    return lerp(lerp(hash(i), hash(i + float2(1, 0)), f.x), lerp(hash(i + float2(0, 1)), hash(i + 1), f.x), f.y);
}
// Eyes lose colours in the dark and see what is left in blue.
float3 nightEye(float3 color, float3 tint, float share) {
    return lerp(color, dot(color, float3(.24, .68, .08)) * tint, share);
}
// Dust between the eye and far land. It takes the colour of the sky near the horizon.
float3 aerial(float3 color, float3 position, float3 eye, float3 view, float dark) {
    float share = .80 * (1 - exp(-max(length(eye - position) - 60, 0) / 420)) * exp(-max(position.y - 4, 0) / 70);
    float glow = exp(-acos(clamp(dot(-view, float3(-sin(AXIS), .05, -cos(AXIS))), -1, 1)) / .30);
    float3 haze = lerp(float3(.30, .100, .030) * (.45 + 1.9 * glow), float3(.0075, .0125, .0400), dark);
    return lerp(color, haze, share);
}
