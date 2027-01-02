// SPDX-License-Identifier: MIT
// A surface that is sealed on its left edge and porous on its right one, at one height within the material.
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    s.wetting=lerp(WETTING_SEALED,WETTING_POROUS,i.uv.x);
    s.height=i.parameters.x;
}

float3 materialColor(MaterialInput i,MaterialSurface s,float3 view,float3 lit) {
    return lit;
}
