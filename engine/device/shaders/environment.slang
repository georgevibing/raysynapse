// Include after mesh.slang. Atlas ABI in materials/environment.hpp.
// Use linear filtering, a linear RGBA16F view and no automatic mip generation.
float2 envOctahedron(float3 d) {
    d/=max(1e-8,dot(abs(d),float3(1)));
    float2 p=d.xz;
    if (d.y<0)
        p=(1-abs(p.yx))*float2(p.x<0 ? -1 : 1,p.y<0 ? -1 : 1);
    return p*.5+.5;
}
float3 envTile(Texture2D<float4> atlas,SamplerState bilinear,float invSize,uint tile,float2 uv) {
    // At an octahedron edge the footprint straddles the last sample and its
    // mirrored neighbour. A whole sample separates it from any different tile.
    float2 location=float2(tile%4,tile/4)+invSize+uv*(1-2*invSize);
    return atlas.SampleLevel(bilinear,location*float2(.25,1./3),0).rgb;
}
float3 envIntegral(Texture2D<float4> atlas,SamplerState bilinear,float invSize,float nv,float rough) {
    // These samples lie at the endpoints. Avoid the directional-map gutters.
    float2 uv=float2(sqrt(nv),rough);
    uv=(.5*invSize+uv*(1-3*invSize))/(1-2*invSize);
    return envTile(atlas,bilinear,invSize,11,uv);
}
float3 envGloss(Texture2D<float4> atlas,SamplerState bilinear,float invSize,float3 r,float rough) {
    float2 uv=envOctahedron(r);
    float level=rough*9;
    uint a=min(uint(level),8u);
    return lerp(envTile(atlas,bilinear,invSize,a,uv),envTile(atlas,bilinear,invSize,a+1,uv),level-float(a));
}
float3 envReflected(Texture2D<float4> atlas,SamplerState bilinear,float invSize,
                    float3 n,float3 v,float rough,float bias,float4 brush) {
    // Interpolate between the peak and the first moment of the lobe.
    // The full centroid drags sharp glints too far from the mirror at grazing.
    bias*=.24+.38*rough;
    float3 centre=lerp(reflect(-v,n),n,bias);
    [branch] if(brush.w<=1) return envGloss(atlas,bilinear,invSize,centre,rough);
    // Filter the narrow axis with the isotropic atlas. Integrate the remaining
    // spread along the tangent, including the zero-slope centre. Normal bending
    // alone would lose the brush orientation when viewed perpendicularly.
    float stretch=brush.w;
    float alpha=rough*rough;
    float nv=saturate(dot(n,v));
    float aV=sqrt(nv*nv+alpha*alpha*(1-nv*nv));
    float slope=alpha*sqrt(max(0.,stretch*stretch-1/(stretch*stretch)))*(1-.15*nv);
    float minorAlpha=alpha/stretch;
    float minorBias=bias/stretch;
    float3 sum=0;
    float total=0;
    [unroll] for(int k=-3;k<=3;k++) {
        int i=abs(k);
        float offset=i==0 ? 0 : (i==1 ? .4 : (i==2 ? .84 : 1.67));
        float w=i==0 ? .19 : (i==1 ? .18 : (i==2 ? .13 : .095));
        float3 h=unit(n+brush.xyz*(k<0 ? -slope : slope)*offset);
        float3 l=reflect(-v,h);
        float nl=saturate(dot(n,l));
        // NDF to reflection Jacobian and correlated masking, with the
        // area-preserving isotropic roughness as a visibility proxy.
        float vh=saturate(dot(v,h));
        float aL=sqrt(nl*nl+alpha*alpha*(1-nl*nl));
        w*=2*nl*vh/max(.000001,dot(n,h)*(nl*aV+nv*aL));
        float3 r=lerp(l,n,minorBias);
        // Keep the sparsely sampled tails from resolving as duplicate glints.
        float spread=minorAlpha+.04*slope*offset*offset;
        sum+=w*envGloss(atlas,bilinear,invSize,r,sqrt(min(1.,spread)));
        total+=w;
    }
    return sum/max(1e-6,total);
}

// Return single-scatter weight and the additional broad, multiple-scatter weight.
void envWeights(float3 f0,float2 table,out float3 single,out float3 multiple) {
    single=lerp(float3(table.y),float3(table.x),f0);
    float3 mean=f0+(1-f0)/21;
    float3 repeat=(1-table.x)*mean;
    multiple=single*repeat/max(float3(1e-5),1-repeat);
}
float3 environmentLight(Texture2D<float4> atlas,SamplerState bilinear,Surface s,Instance a,float3 view) {
    uint width,height;
    atlas.GetDimensions(width,height);
    float invSize=4./float(width);
    float3 n=s.n;
    float3 v=unit(view+n*max(0.,.001-dot(view,n)));
    float nv=saturate(dot(n,v)), rough=max(.072,s.rough);
    float3 pigment=saturate(s.base.rgb);
    float3 diffuse=envTile(atlas,bilinear,invSize,10,envOctahedron(n));
    float3 table=envIntegral(atlas,bilinear,invSize,nv,rough);
    float3 specular=envReflected(atlas,bilinear,invSize,n,v,rough,table.z,s.brush);
    float3 single,multiple;
    envWeights(lerp(float3(.04),pigment,s.metal),table.xy,single,multiple);
    float3 transmission=saturate(1-single-multiple)*(1-s.metal);
    float3 base=specular*single+diffuse*(multiple+pigment*transmission);
    [branch] if(a.detail.z>0) {
        float coatRough=max(.1432,rough*.76916);
        float3 film=envIntegral(atlas,bilinear,invSize,nv,coatRough);
        float3 reflected=envReflected(atlas,bilinear,invSize,n,v,coatRough,film.z,float4(0));
        envWeights(float3(.04),film.xy,single,multiple);
        base=lerp(base,base*saturate(1-single-multiple)+single*reflected+multiple*diffuse,saturate(a.detail.z));
    }
    return base*s.ao;
}
