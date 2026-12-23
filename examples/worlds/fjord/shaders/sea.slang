// SPDX-License-Identifier: MIT
// The water of the fjord (kind 0) and the ice, which rides on the same waves (1).
#include "waves.slang"
#include "water.slang"
#include "ice.slang"

void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    if (takeKind(i.parameters) < .5) waterVertex(i, v);
    else iceVertex(i, v);
}
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float kind = takeKind(i.parameters);
    // There is much more water than ice in the picture, so the ice reads the maps of the water for nothing.
    Sheets sheets = readSheets(i.position.xz, i.parameters.w);
    float3 px = ddx(i.position), py = ddy(i.position);
    if (kind < .5) waterSurface(i, sheets, s);
    else iceSurface(i, px, py, s);
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    float kind = takeKind(i.parameters);
    float2 ripples = readRipples(i.position, i.parameters.w);
    if (kind < .5) lit = waterColor(i, s, ripples, lit);
    else lit += s.color * s.occlusion * float3(.010, .075, .145); // Snow all round keeps the shade of the ice blue.
    return throughAir(lit, i.position, i.parameters.xyz, i.parameters.w);
}
