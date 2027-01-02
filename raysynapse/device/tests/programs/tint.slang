// SPDX-License-Identifier: MIT
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    s.color = i.uv.x > .5 ? float3(.1, .7, .2) : float3(.8, .5, .1);
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit; }
