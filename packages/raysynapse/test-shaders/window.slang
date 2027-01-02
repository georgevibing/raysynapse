// Shows the scene behind the surface without its red channel.
void materialSurface(MaterialInput i, inout MaterialSurface s) {}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return behind().color * float3(0, 1, 1); }
