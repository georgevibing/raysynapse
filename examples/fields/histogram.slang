// A non-fluid use of the same interface. Integral samples vote for one
// of 256 luminance bins. A single atomic cursor also compacts their IDs.
#ifdef FIELD_GRAPH
void fieldKernel(uint i,uint kernel) {
    if(kernel==0u) {
        fieldScatterBits(0,i,0u);
    } else if(kernel==1u) {
        uint p=(i*37u+uint(fieldInput(0).x))&255u;
        uint bin=(p*p/256u+uint(fieldInput(0).x))&255u;
        fieldAdd(0,bin,0,1u);
        uint index=fieldAdd(1,0,0,1u);
        fieldScatter(2,index,float4(float(i),float(bin),0.,1.));
        // These invalid accesses must leave the neighboring cursor intact.
        fieldAdd(0,256u,0,1u);
        fieldAdd(0,255u,4u,1u);
        fieldScatter(1,0,float4(1.));
    } else {
        fieldScatter(1,i,float4(float(fieldBits(0,i).x),0.,0.,1.));
    }
}
#else
bool fieldShade(FieldRay ray,inout float3 radiance) {
    uint bin=uint(ray.pixel.x*.4);
    float h=fieldRead(fieldCount()-256u+bin).x;
    float level=1.-ray.pixel.y/360.;
    float3 ink=lerp(float3(.025,.35,.72),float3(2.,.84,.22),float(bin)/255.);
    radiance=level<sqrt(h/4200.) ? ink : float3(.006,.011,.02);
    return true;
}
#endif
