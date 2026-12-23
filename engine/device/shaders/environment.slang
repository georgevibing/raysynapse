// Include after mesh.slang. Atlas ABI in materials/environment.hpp.
#ifdef REFLECT
// Screen-space reflection of this pixel in environment units and its confidence. The scene
// program sets it before environmentLight. See reflections.slang.
static float4 reflectSpecular=0;
static float3 reflectedVisibility=1.; // Open share of the light that a reflection does not replace.
#endif
// Use linear filtering, a linear RGBA16F view and no automatic mip generation.
float2 envOctahedron(float3 d) {
    d/=max(1e-8,dot(abs(d),float3(1)));
    float2 p=d.xz;
    if (d.y<0)
        p=(1-abs(p.yx))*float2(p.x<0 ? -1 : 1,p.y<0 ? -1 : 1);
    return p*.5+.5;
}
float3 envTile(Texture2D<float4> atlas,SamplerState bilinear,float invSize,uint tile,float2 uv,float rowScale) {
    // At an octahedron edge the footprint straddles the last sample and its
    // mirrored neighbour. A whole sample separates it from any different tile.
    float2 location=float2(tile%4,tile/4)+invSize+uv*(1-2*invSize);
    return atlas.SampleLevel(bilinear,location*float2(.25,rowScale),0).rgb;
}
float3 envIntegral(Texture2D<float4> atlas,SamplerState bilinear,float invSize,float nv,float rough,float rowScale) {
    // These samples lie at the endpoints. Avoid the directional-map gutters.
    float2 uv=float2(sqrt(nv),rough);
    uv=(.5*invSize+uv*(1-3*invSize))/(1-2*invSize);
    return envTile(atlas,bilinear,invSize,11,uv,rowScale);
}

// Receiver inside an optional local box. Zero weight keeps the atlas distant.
struct EnvReceiver {
    float3 position;
    float weight;
    float rowScale;
};
EnvReceiver envDistant() {
    EnvReceiver q;
    q.position=float3(0);
    q.weight=0;
    q.rowScale=1./3;
    return q;
}
#ifdef TRANSPORT
// Uniform ABI and CPU counterparts in materials/probes.hpp.
EnvReceiver envLocal(float3 position) {
    EnvReceiver q=envDistant();
    [branch] if(holds(PART_EFFECTS) && frame.probeCenter.w>0) {
        q.position=clamp(position,frame.probeLower.xyz,frame.probeUpper.xyz);
        float outside=length(position-q.position);
        q.weight=frame.probeCenter.w*(1-smoothstep(0.,frame.probeLower.w,outside));
    }
    return q;
}
// Intersect the reflecting box, then look at the hit from the capture position.
void envParallax(EnvReceiver q,inout float3 r,inout float rough) {
    float3 d=unit(r);
    float3 side=float3(d.x<0 ? 0 : 1,d.y<0 ? 0 : 1,d.z<0 ? 0 : 1);
    float3 wall=lerp(frame.probeLower.xyz,frame.probeUpper.xyz,side);
    float3 steps=abs(wall-q.position)/max(abs(d),float3(1e-6));
    float travel=min(steps.x,min(steps.y,steps.z));
    float3 seen=q.position+d*travel-frame.probeCenter.xyz;
    float distance=max(1e-6,length(seen));
    // The same lobe covers less of a nearby wall than at the capture position.
    float contact=lerp(rough*saturate(travel/distance),rough,rough);
    r=unit(lerp(d,seen/distance,q.weight));
    rough=lerp(rough,contact,q.weight);
}
// Trilinear spherical mean with one linear band around a shared light direction.
float3 envVolume(float3 position,float3 n) {
    float inset=frame.probeUpper.w;
    float3 lo=frame.probeLower.xyz+inset, hi=frame.probeUpper.xyz-inset;
    float3 t=saturate((position-lo)/max(hi-lo,float3(1e-6)));
    float3 sum=0;
    [unroll] for(int k=0;k<8;++k) {
        float weight=((k&1)!=0 ? t.x : 1-t.x)*((k&2)!=0 ? t.y : 1-t.y)*((k&4)!=0 ? t.z : 1-t.z);
        float4 corner=frame.probeIrradiance[k];
        uint bits=uint(corner.w);
        float3 axis=float3(float(bits&255u),float((bits>>8)&255u),float((bits>>16)&255u));
        axis=(axis-256*step(float3(128),axis))/127;
        sum+=corner.rgb*(weight*max(0.,1+dot(axis,n)));
    }
    return sum;
}
#endif

float3 envLobe(Texture2D<float4> atlas,SamplerState bilinear,float invSize,float3 r,float rough,
               float rowScale,uint first) {
    float2 uv=envOctahedron(r);
    float level=rough*9;
    uint a=min(uint(level),8u);
    return lerp(envTile(atlas,bilinear,invSize,first+a,uv,rowScale),
                envTile(atlas,bilinear,invSize,first+a+1,uv,rowScale),
                // The local atlas stores GGX kernels with slope width alpha = (tile/9)^2.
                first==0 ? level-float(a) : (level*level-float(a*a))/float(2*a+1));
}
float3 envGloss(Texture2D<float4> atlas,SamplerState bilinear,float invSize,float3 r,float rough,EnvReceiver q) {
#ifdef TRANSPORT
    [branch] if(q.weight>0) {
        [branch] if(q.rowScale<.25) {
            // Correct the box lookup in full and fade the radiance. The sky
            // remains at infinity and keeps the material's own roughness.
            float blend=q.weight;
            q.weight=1;
            float3 localR=r;
            float localRough=rough;
            envParallax(q,localR,localRough);
            float3 local=envLobe(atlas,bilinear,invSize,localR,localRough,q.rowScale,12);
            [branch] if(blend>=1.) return local;
            return lerp(envLobe(atlas,bilinear,invSize,r,rough,q.rowScale,0),local,blend);
        }
        // A single atlas with probes keeps the original direction fade.
        envParallax(q,r,rough);
    }
#endif
    return envLobe(atlas,bilinear,invSize,r,rough,q.rowScale,0);
}
float3 envReflected(Texture2D<float4> atlas,SamplerState bilinear,float invSize,
                    float3 n,float3 v,float rough,float bias,float4 brush,EnvReceiver q) {
    // Interpolate between the peak and the first moment of the lobe.
    // The full centroid drags sharp glints too far from the mirror at grazing.
    bias*=.24+.38*rough;
    float3 centre=lerp(reflect(-v,n),n,bias);
    [branch] if(brush.w<=1) return envGloss(atlas,bilinear,invSize,centre,rough,q);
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
        sum+=w*envGloss(atlas,bilinear,invSize,r,sqrt(min(1.,spread)),q);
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
float3 environmentResponse(Texture2D<float4> atlas,SamplerState bilinear,Surface s,Instance a,float3 view,EnvReceiver q) {
    uint width,height;
    atlas.GetDimensions(width,height);
    // Both layouts are four tiles across. A local bake adds three rows.
#ifndef PLAIN_MATERIAL
    q.rowScale=height>width ? 1./6 : 1./3;
#endif
    float invSize=4./float(width);
    float3 n=s.n;
    float3 v=unit(view+n*max(0.,.001-dot(view,n)));
    float nv=saturate(dot(n,v)), rough=max(.072,s.rough);
    float3 pigment=saturate(s.base.rgb);
    float3 matte=n;
#ifdef LOBES
    matte=matteNormal(s);
#endif
    float3 diffuse=envTile(atlas,bilinear,invSize,10,envOctahedron(matte),q.rowScale);
#ifdef TRANSPORT
    [branch] if(q.weight>0) diffuse=lerp(diffuse,envVolume(q.position,matte),q.weight);
#endif
    float3 table=envIntegral(atlas,bilinear,invSize,nv,rough,q.rowScale);
    float3 specular=envReflected(atlas,bilinear,invSize,n,v,rough,table.z,s.brush,q);
#ifdef REFLECT
    // Darken the distant fallback once. A screen hit already carries its own shading.
    diffuse*=reflectedVisibility;
    specular*=reflectedVisibility;
#ifdef LOBES
    if(!s.lobe.coatMirror)
#endif
    specular=lerp(specular,reflectSpecular.rgb,reflectSpecular.a);
#endif
    float3 single,multiple;
#ifdef LOBES
    // Coloured F0 and F90 = specular strength. Transmission takes its share of the diffuse.
    float3 f0=lerp(lobeF0(s.lobe),pigment,s.metal);
    single=f0*(table.x-table.y)+lerp(s.lobe.specular,1.,s.metal)*table.y;
    float3 repeat=(1-table.x)*(f0+(1-f0)/21);
    multiple=single*repeat/max(float3(1e-5),1-repeat);
    float3 transmission=saturate(1-single-multiple)*((1-s.metal)*(1-s.lobe.transmission)*irisEven(s.lobe));
#else
    envWeights(lerp(float3(.04),pigment,s.metal),table.xy,single,multiple);
    float3 transmission=saturate(1-single-multiple)*(1-s.metal);
#endif
    float3 base=specular*single+diffuse*(multiple+pigment*transmission);
#ifdef SCATTER
    scatterLit=diffuse*transmission*s.ao;
#endif
#ifdef LOBES
    [branch] if(max3(s.lobe.sheen)>0) {
        // The broad sheen lobe sees the irradiance about the normal.
        float e=sheenAlbedoAt(nv,s.lobe.sheenRough);
        base=diffuse*s.lobe.sheen*(e/max(1.,e))+base*max(0.,1-max3(s.lobe.sheen)*e);
#ifdef SCATTER
        scatterLit*=max(0.,1-max3(s.lobe.sheen)*e);
#endif
    }
#endif
    [branch] if(a.detail.z>0) {
        float coatRough=max(.1432,rough*.76916);
#ifdef LOBES
        // A coat with its own surface reflects at its own normal and roughness.
        bool own=s.lobe.coatRough>=0;
        if(own) {
            coatRough=max(.072,s.lobe.coatRough);
            n=s.lobe.coatN;
            v=unit(view+n*max(0.,.001-dot(view,n)));
            nv=saturate(dot(n,v));
        }
#endif
        float3 film=envIntegral(atlas,bilinear,invSize,nv,coatRough,q.rowScale);
        float3 reflected=envReflected(atlas,bilinear,invSize,n,v,coatRough,film.z,float4(0),q);
#ifdef REFLECT
        reflected*=reflectedVisibility;
#ifdef LOBES
        // The hit was traced for the coat, or for a base about as glossy that faces the same way.
        if(own && (s.lobe.coatMirror || coatRough<1.33*rough))
            reflected=lerp(reflected,reflectSpecular.rgb,
                           reflectSpecular.a*(s.lobe.coatMirror ? 1. : smoothstep(.99,.999,dot(n,s.n))));
#endif
#endif
        envWeights(float3(.04),film.xy,single,multiple);
#ifdef SCATTER
        scatterLit*=lerp(1.,saturate(1-single-multiple),saturate(a.detail.z));
#endif
        base=lerp(base,base*saturate(1-single-multiple)+single*reflected+multiple*diffuse,saturate(a.detail.z));
    }
    return base*s.ao;
}
// A distant source, the same from every position.
float3 environmentLight(Texture2D<float4> atlas,SamplerState bilinear,Surface s,Instance a,float3 view) {
    return environmentResponse(atlas,bilinear,s,a,view,envDistant());
}
#ifdef TRANSPORT
// Pass the world-space receiver to apply the local volume in the frame.
float3 environmentLight(Texture2D<float4> atlas,SamplerState bilinear,Surface s,Instance a,float3 view,float3 position) {
    return environmentResponse(atlas,bilinear,s,a,view,envLocal(position));
}
#endif
