// SPDX-License-Identifier: MIT
// Everything thin that hangs in the air: the spray and its mist (kind 0) and the aurora (1).
#include "waves.slang"
#include "spray.slang"
#include "aurora.slang"

void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    if (takeKind(i.parameters) < .5) sprayVertex(i, v);
    else auroraVertex(i, v);
}
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float kind = takeKind(i.parameters);
    Clump clump = readClump(i);
    if (kind < .5) spraySurface(i, clump, s);
    else auroraSurface(i, clump.ux, clump.uy, s);
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return takeKind(i.parameters) < .5 ? throughAir(lit, i.position, i.parameters.xyz, i.parameters.w) : lit;
}
