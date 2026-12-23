// SPDX-License-Identifier: MIT
// Rock, sand, coral, boats and buoys. solid.slang gives the look above and below the surface.
// Here leaves sway, and what lies deep wavers a little, as seen through the ripples.
#include "solid.slang"

void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    float t = i.parameters.x;
    float3 p = i.position;
    float bend = i.parameters.z * i.uv.y * i.uv.y;
    p.x += bend * sin(t * 1.7 + p.z * 2.3 + i.origin.x);
    p.z += bend * cos(t * 1.3 + p.x * 2.1 + i.origin.z);
    float depth = saturate(-p.y * .6) * .045 * step(1e-4, i.parameters.y);
    p.x += depth * sin(t * 1.9 + p.z * 2.4 + p.y);
    p.z += depth * cos(t * 1.6 + p.x * 2.1);
    v.position = p;
}
