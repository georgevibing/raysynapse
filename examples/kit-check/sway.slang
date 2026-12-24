// Plants in the wind, for the grove of reference/dense-scene.mjs. A plant leans more the higher it is, and what
// is thin shakes. Copies at different places move at different times.
// parameters: x = how far the top leans, y = how high the top is, z = how far a leaf shakes, all in mesh
// units, w = radians per second. A vertex moves by at most x + 2 z.
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    float phase=dot(i.origin.xz,float2(.13,.17)),turn=i.parameters.w*i.time+phase,high=saturate(i.position.y/i.parameters.y);
    float lean=i.parameters.x*high*high*(.6+.4*sin(turn));
    float3 shake=sin(dot(i.position,float3(3.1,2.3,4.7))+float3(4.1,5.3,4.7)*turn+float3(0,2,4));
    v.position+=float3(.8,0,.6)*lean+i.parameters.z*high*shake;
}

void materialSurface(MaterialInput i, inout MaterialSurface s) {}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
