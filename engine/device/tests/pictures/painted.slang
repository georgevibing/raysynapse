// SPDX-License-Identifier: MIT
// The card reads one RGBA and one single-channel picture. The middle and
// last outputs each depend on two inputs, so all five bytes matter.
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    int2 cell=clamp(int2(i.uv*4),int2(0),int2(3));
    float4 paint=hostPicture0.Load(int3(cell,0));
    float mask=hostPicture1.Load(int3(cell,0)).r;
    if(i.parameters.x>0.) {
        paint=hostPicture0.SampleLevel(wrap,i.uv,0);
        mask=hostPicture1.SampleLevel(wrap,i.uv,0).r;
    }
    if(i.parameters.y>0.) s.alpha=mask;
    if(i.parameters.w>0.) s.emissive=s.emissive.bgr;
    s.color=float3(paint.r,.5*(paint.g+paint.a),.5*(paint.b+mask));
}

float3 materialColor(MaterialInput i,MaterialSurface s,float3 view,float3 lit) {
    return i.parameters.z>0. ? lit.bgr : lit;
}
