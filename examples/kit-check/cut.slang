// Holes in a mesh through its alpha and the material cutoff. The renderer may then test depth early.
// cut-discard.slang cuts the same holes itself. Both must give the same picture.
#ifndef CUT
#define CUT s.alpha = .2
#endif
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float3 p = i.local * 9;
    if (sin(p.x) * sin(p.y + .7) * sin(p.z + .3) > .08) CUT;
    s.roughness = .3;
    s.emissive += float3(.02, .05, .1) * saturate(s.normal.y);
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit; }
