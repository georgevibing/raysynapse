// SPDX-License-Identifier: MIT
// An opaque surface of a host that shows what lies behind it with its channels in another order. A surface
// in front can then tell the wall from this picture of the wall.
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    s.color = 0.;
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return behind().color.brg;
}
