// SPDX-License-Identifier: MIT
// What starts from the maps of its material: the work of people (kind 0) and the whale (1). The land reads its maps in its
// own way. In one shader with these it would pay for the ordinary reading as well, so it has its own.
#include "air.slang"
#include "plain.slang"
#include "whale.slang"

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float kind = takeKind(i.parameters);
    float3 across = ddx(s.normal), down = ddy(s.normal); // Outside of any branch, for both.
    if (kind < .5) plainSurface(i, s);
    else whaleSurface(i, across, down, s);
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    if (takeKind(i.parameters) > .5) lit = whaleColor(i, s, lit);
    return throughAir(lit, i.position, i.parameters.xyz, i.parameters.w);
}
