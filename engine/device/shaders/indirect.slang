// SPDX-License-Identifier: MIT
// Photometric raster only. See indirect.cpp for the light list tail layout.
// Opaque from both sides. Ignore contacts within 0.1 mm of the segment endpoints.
bool patchClear(uint first, uint end, uint source, float3 p, float3 d, float epsilon) {
    [loop] for(uint wall=first;wall<end;wall+=16u) {
        if(wall==source) continue;
        float3 center=localRecord(wall).xyz;
        float3 n=localRecord(wall+4u).xyz;
        float den=dot(n,d);
        if(den==0.) continue;
        float t=dot(n,center-p)/den;
        if(t<=epsilon||t>=1.-epsilon) continue;
        float3 q=(p-center)+t*d;
        if(abs(dot(q,localRecord(wall+8u).xyz))<=1. && abs(dot(q,localRecord(wall+12u).xyz))<=1.)
            return false;
    }
    return true;
}

// Incident irradiance divided by pi. The caller applies receiver reflectance and AO once.
float3 patchLight(float3 p,float3 n) {
    if(frame.bounce.w>=0.) return 0.;
    uint header=uint(-frame.bounce.w);
    uint first=header+4u, end=first+16u*uint(asfloat(lightSet[header]));
    float radius=frame.bounce.y;
    float3 sum=0.;
    [loop] for(uint face=first;face<end;face+=16u) {
        float4 center=localRecord(face);
        float4 axis=localRecord(face+4u);
        float height=dot(axis.xyz,p-center.xyz);
        if(height<=.0001||height>=radius) continue;
        [loop] for(uint at=uint(center.w);at<uint(axis.w);at+=8u) {
            float4 cell=localRecord(at);
            float3 d=cell.xyz-p;
            float d2=dot(d,d);
            float cosine=dot(n,d);
            if(cosine<=0.||d2>=radius*radius) continue;
            float inv=rsqrt(max(d2,1.e-10));
            if(!patchClear(first,end,face,p,d,.0001*inv)) continue;
            // Oriented disk form factor, bounded at contact. Fade the last fifth of support.
            float weight=cosine*height*inv*inv*cell.w/(PI*d2+cell.w);
#ifdef OPEN_AIR
            // The last number is the share of this light that comes from the sun.
            weight*=1.-localRecord(at+4u).w*(1.-cloudLeft);
#endif
            sum+=localRecord(at+4u).xyz*(weight*(1.-smoothstep(.8*radius,radius,d2*inv)));
        }
    }
    return sum;
}
