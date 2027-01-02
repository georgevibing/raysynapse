// raysynapse: lobes
// A shader with lobes, behindAlong() and vertex displacement. It has no effect while its parameters are 0.
void materialSurface(MaterialInput i, inout MaterialSurface s) {}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit + i.parameters.x * behindAlong(-view, 2).color; }
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) { v.position += i.parameters.y * v.normal; }
