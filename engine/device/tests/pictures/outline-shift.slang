// SPDX-License-Identifier: MIT
// Moves the card sideways in mesh space. Its outline has to follow.
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    v.position.x+=i.parameters.w;
}

void materialSurface(MaterialInput i, inout MaterialSurface s) {}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
