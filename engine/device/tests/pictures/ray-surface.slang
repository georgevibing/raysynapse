// SPDX-License-Identifier: MIT
// A solid receiver keeps its green channel for the shadow measurement.
// Red distinguishes the host camera from the stock camera.
void materialSurface(MaterialInput i, inout MaterialSurface s) {}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return float3(0., lit.g, lit.b);
}
