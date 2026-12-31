// SPDX-License-Identifier: MIT
// The material moves in mesh space. Its pixel shader samples the live
// wall beyond it, or shows the measured distance to that wall in red.
// Mode 4 shows how far the wall lies behind z = 0, 2.5 mm as full light. Mode 5 leaves the light as it is,
// and mode 6 also the colour of the surface.
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    v.position.x+=i.parameters.w;
}

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    if(i.parameters.x!=6.) s.color=0.;
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    if(i.parameters.x==1.) return behind(float2(.25,0.)).color;
    if(i.parameters.x==2.) return behindAlong(float3(1.,0.,-1.),2.).color;
    if(i.parameters.x==3.) {
        Behind seen=behind();
        return seen.distance==BEHIND_FAR ? float3(0.,0.,1.) : float3(seen.distance,seen.depth,0.);
    }
    if(i.parameters.x>=5.) return lit;
    if(i.parameters.x==4.) return float3(0.,-400.*behind().position.z,0.);
    return behind().color;
}
