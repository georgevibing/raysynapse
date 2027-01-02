// SPDX-License-Identifier: MIT
// Water and everything that glows, falls or flies. One shader for the same reason as solid.slang.
// parameters.w: 0 to 5 see glow.slang, from 100 the pool.
#include "common.slang"
#include "glow.slang"
#include "water.slang"

void materialVertex(MaterialVertexInput i, inout MaterialVertex v) { glowVertex(i, v); }
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float2 slope = slopes(i.position.xz, i.parameters.w - 100); // Derivatives have to be in uniform control flow in WGSL, so this comes before the branch.
    if (i.parameters.w > 50) waterSurface(i, slope, s);
    else glowSurface(i, s);
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    // The light on the pool is already weighed by its angle, and blending weighs it again.
    return i.parameters.w > 50 ? lit / max(s.alpha, .035) : lit;
}
