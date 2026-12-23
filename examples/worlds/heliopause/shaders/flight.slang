// SPDX-License-Identifier: MIT
// The ways that sand takes from the dunes into the ring, shared by dust.slang and cable.slang. The ground
// part is the same as in ../flight.hpp.
static const float3 PULL_FROM = float3(-6.2, 10, -15.9); // The black hole, as HOLE in sky.slang.

// A bent line over the ground from one place to another, k from 0 to 1.
float2 groundWay(float2 from, float2 to, float k) {
    float2 d = to - from;
    return from + d * k + float2(-d.y, d.x) * (.20 * sin(PI * k) * (1 - .35 * k));
}
// Where the hole seems to stand in the opening, seen from the camera.
float2 holeSeen(float3 eye) { return eye.xy + (PULL_FROM - eye).xy * ((.6 - eye.z) / (PULL_FROM.z - eye.z)); }

// From the lower edge of the opening in a spiral to the edge of the hole, m from 0 to 1.
// close = how near it comes, in metres. The hole ends at 3.7.
float3 spiralWay(float2 start, float2 hole, float turns, float close, float m) {
    float2 d = start - float2(0, 9);
    float a = atan2(d.y, d.x) + turns * m * (.55 + .45 * m), r = lerp(length(d), close, pow(max(m, 1e-4), .85));
    float2 middle = lerp(float2(0, 9), hole, m * m * (3 - 2 * m));
    return float3(middle + r * float2(cos(a), sin(a)), lerp(2.4, .55, saturate(m * 3)));
}
// The blue-white light of the rail and the orange light of the gas on sand in the air at p.
float3 airGlow(float3 p, float3 eye, float t) {
    float3 d = p - float3(0, 9, 1);
    float ring = abs(length(d.xy) - 10.2), near = 1 / (1 + (ring * ring + d.z * d.z) * .035);
    float3 glow = lerp(float3(1.0, .52, .22), float3(.13, .37, 1.0), coldAt(t)) * near * (.05 + 2.1 * powerAt(t));
    float hot = smoothstep(9.0, 5.4, length(p.xy - holeSeen(eye))) * smoothstep(5, 2, p.z) * openAt(t);
    return lerp(glow, float3(1.9, .62, .14), hot);
}
