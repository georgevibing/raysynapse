// Lifts the shape by parameters.x and shows it green.
void materialSurface(MaterialInput i, inout MaterialSurface s) {}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return float3(0, 1, 0); }
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) { v.position.y += i.parameters.x; }
