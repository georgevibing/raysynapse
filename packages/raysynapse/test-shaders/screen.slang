// Shows the first picture that the page paints.
void materialSurface(MaterialInput i, inout MaterialSurface s) {}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return hostPicture0.SampleLevel(wrap, i.uv, 0).rgb; }
