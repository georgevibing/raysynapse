// SPDX-License-Identifier: MIT
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {}
void materialSurface(MaterialInput i, inout MaterialSurface s) {}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
