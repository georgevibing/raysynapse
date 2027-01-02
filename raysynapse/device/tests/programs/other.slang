// SPDX-License-Identifier: MIT
// Has the same stages and inputs as tint.slang, so its programs can take the place of those during play.
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    s.color = i.uv.y > .5 ? float3(.1, .2, .9) : float3(.7, .1, .6);
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit; }
