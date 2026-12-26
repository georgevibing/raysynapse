// The same for a shader that moves its vertices and looks behind its surface. parameters.w below zero moves it out by
// that many mesh units.
#define materialColor keptColor
#include "kept.slang"
#undef materialColor
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) { v.position += i.normal * max(0, -i.parameters.w); }
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return behind().distance < 0 ? 0 : lit; // It is never below zero.
}
