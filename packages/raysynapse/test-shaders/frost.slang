// raysynapse: lobes
// Glass with a higher roughness on the side with x > 0.
void materialSurface(MaterialInput i, inout MaterialSurface s) { s.roughness = i.local.x > 0 ? .5 : .02; }
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit; }
