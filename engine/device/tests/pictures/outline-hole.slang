// SPDX-License-Identifier: MIT
// Cuts a square hole of half the width and height out of the card.
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    if(all(abs(i.uv-.5)<.25)) s.alpha=0.;
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
