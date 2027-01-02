#include "types.slang"
#ifdef TRANSPORT
#include "constants.slang"
bool motionPacked(uint id) {return frame.temporal.z>=0&&id>=uint(max(0,frame.temporal.z));}
#endif
float4 vertexColor(float4 packed) {
    uint p=uint(packed.w);
    return float4(float3(p&255u,(p>>8)&255u,p>>16)/255,1);
}
#include "surface.slang"
#include "../../materials/surface.slang"

[[vk::binding(1,0)]] StructuredBuffer<Instance> instances : register(t0);
[[vk::binding(2,0)]] SamplerState wrap : register(s0);
[[vk::binding(0,1)]] Texture2D<float4> albedo : register(t1);
[[vk::binding(1,1)]] Texture2D<float4> normalMap : register(t2);
[[vk::binding(2,1)]] Texture2D<float4> orm : register(t3);
#ifdef LOBES
#include "lobes.slang"
// MaterialLobes maps, bound per material. Missing maps are white, or for the direction
// (1, 0.5, 1): the factors then draw unchanged. The packed browser program also has the coat
// maps, the strength and roughness in one. Its independent one has no room for them (LOBE_NO_COAT).
[[vk::binding(0,2)]] Texture2D<float4> transmissionMap : register(t0,space2);
[[vk::binding(1,2)]] Texture2D<float4> sheenColourMap : register(t1,space2);
#ifdef LOBE_PACKED
[[vk::binding(2,2)]] Texture2D<float4> anisotropyMap : register(t2,space2);
[[vk::binding(3,2)]] Texture2D<float4> specularColourMap : register(t3,space2);
[[vk::binding(4,2)]] Texture2D<float4> coatMap : register(t4,space2);
[[vk::binding(5,2)]] Texture2D<float4> coatNormalMap : register(t5,space2);
#else
[[vk::binding(2,2)]] Texture2D<float4> sheenRoughnessMap : register(t2,space2);
[[vk::binding(3,2)]] Texture2D<float4> anisotropyMap : register(t3,space2);
[[vk::binding(4,2)]] Texture2D<float4> specularMap : register(t4,space2);
[[vk::binding(5,2)]] Texture2D<float4> specularColourMap : register(t5,space2);
#ifndef LOBE_NO_COAT
[[vk::binding(6,2)]] Texture2D<float4> coatMap : register(t6,space2);
[[vk::binding(7,2)]] Texture2D<float4> coatRoughnessMap : register(t7,space2);
[[vk::binding(8,2)]] Texture2D<float4> coatNormalMap : register(t8,space2);
#endif
#endif
// Factors times maps as glTF defines them. The glTF anisotropy direction (red, green in the
// tangent frame) turns detail.xy, and blue scales its strength. Mirrored by
// render::lobes::sampled.
void lobeMaps(inout Lobes l,inout float4 detail,float2 uv) {
    // A material scatters light or transmits it, so one map serves either.
    float2 through=transmissionMap.Sample(wrap,uv).rg;
    l.transmission*=through.r;
    [flatten] if(l.scatter>0) {
        l.scatter*=through.r;
        l.thickness*=through.g;
    }
#ifdef LOBE_PACKED
    float4 sheen=sheenColourMap.Sample(wrap,uv);
    float4 spec=specularColourMap.Sample(wrap,uv);
    l.sheen*=sheen.rgb;
    l.sheenRough*=sheen.a;
    l.specular*=spec.a;
    l.specColour*=spec.rgb;
#else
    l.sheen*=sheenColourMap.Sample(wrap,uv).rgb;
    l.sheenRough*=sheenRoughnessMap.Sample(wrap,uv).a;
    l.specular*=specularMap.Sample(wrap,uv).a;
    l.specColour*=specularColourMap.Sample(wrap,uv).rgb;
#endif
    float3 turn=anisotropyMap.Sample(wrap,uv).rgb;
    float2 d=turn.xy*2-1;
    d=dot(d,d)>1e-8 ? d*rsqrt(dot(d,d)) : float2(1,0);
    if(l.gltfBrush) detail.xy=float2(detail.x*d.x-detail.y*d.y,detail.x*d.y+detail.y*d.x)*turn.z;
    // The same map gives the direction of the strands, which without it run along v.
    [flatten] if(l.hair>0 && l.strandMap) detail.xy=float2(detail.y*d.x+detail.x*d.y,detail.y*d.y-detail.x*d.x);
}
// The surface of a coat with its own roughness: the smooth normal of the mesh, or its own map.
// `rough` is the base below. Only the materials with coat maps pay for the lookups.
void coatSurface(inout Lobes l,inout float coat,float rough,float3 n,float3 t,float3 b,float side,
                 float2 uv,float2 du,float2 dv) {
    l.coatN=n*side;
    [branch] if(l.coatRough>=0 && coat>0) {
#ifndef LOBE_NO_COAT
        [branch] if(l.coatMask) coat*=coatMap.SampleGrad(wrap,uv,du,dv).r;
#ifdef LOBE_PACKED
        [branch] if(l.coatGloss) l.coatRough*=coatMap.SampleGrad(wrap,uv,du,dv).g;
#else
        [branch] if(l.coatGloss) l.coatRough*=coatRoughnessMap.SampleGrad(wrap,uv,du,dv).g;
#endif
        [branch] if(l.coatBumps) {
            float3 m=coatNormalMap.SampleGrad(wrap,uv,du,dv).xyz*2-1;
            l.coatN=unit(n*m.z+(m.x*t+m.y*b)*l.coatScale)*side;
        }
#endif
        // One reflection is traced for each pixel. It follows a coat that is clearly glossier than the base.
        l.coatMirror=coat>0 && l.coatRough<.75*rough;
    }
}
#endif
#ifdef LOBE_SHADOW
// Shadow of a transmissive lobed surface (Quality::lobes): strength 1 - transmission x (1 - metallic), from the
// factors, cast whole or not at all. Below 0.5 the caster leaves no shadow; from 0.5 up it casts a full one. A dithered
// partial shadow would show its pattern after the page and cascade filters. Mirrored by render::lobes::shadowStrength.
// The transmission factor is the low half of normal.w.z.
bool lobeShadowCut(Instance a) {
    float through=f16tof32(asuint(a.normal.w.z))*(1-saturate(a.surface.y));
    return through>.5;
}
// As hairStored in lobes.slang.
bool lobeHair(Instance a) { return (asuint(a.normal.w.w)&0x8000u)!=0u && (asuint(a.normal.w.x)>>31)!=0u; }
#endif

#ifndef WEB
struct Draw {
    uint id;      // Object index, set only by the forward renderer. Other programs read a vertex stream.
    uint cutDone; // Not zero where a depth draw has cut the holes. See alphaCut.
    uint points;  // Not zero where the light points represent this surface. See fieldPoints.
};
ConstantBuffer<Draw> command : register(b1);
#endif
// The alpha test. With 4x samples a colour can leave its range at the edge of a triangle. Terrain keeps
// a layer weight in alpha, so a value just below zero must not cut a surface without a cutoff.
// A host surface may cut along noise, whose rounding can differ between two programs. After a depth draw the second
// must not cut again, or its pixel stays empty.
bool alphaCut(float alpha,Instance a) {
#ifdef EARLY_DEPTH
    if(command.cutDone!=0) return false;
#endif
    return max(alpha,0.)<a.surface.w;
}

#ifdef CLUSTERS
// Quality::virtualGeometry. The index list that clusters.slang wrote names a cluster and one of its corners.
struct DrawnCluster {
    uint4 place; // Instance, first corner, a number that stays the same from frame to frame.
    float4 grid; // Origin and step of the positions.
    uint4 draw;  // Its last number is zero unless the corners follow joints. See cluster-pose.slang.
};
[[vk::binding(0,3)]] StructuredBuffer<DrawnCluster> drawnClusters : register(t0,space3);
[[vk::binding(1,3)]] StructuredBuffer<uint> clusterWords : register(t1,space3);
[[vk::binding(2,3)]] StructuredBuffer<float4> clusterRows : register(t2,space3);
#define CLUSTER_WORD(i) clusterWords[i]
#define CLUSTER_ROW(i) clusterRows[i]
#include "cluster-pose.slang"
float3 packedDirection(uint p) {
    float2 e=max(float2(int2(int(p<<16)>>16,int(p)>>16))/32767.,-1.);
    float3 v=float3(e,1.-abs(e.x)-abs(e.y));
    float fold=max(-v.z,0.);
    v.x+=v.x>=0. ? -fold : fold;
    v.y+=v.y>=0. ? -fold : fold;
    return normalize(v);
}
// As render::clusters::corner. `key` stands for the vertex index of an ordinary draw.
Input clusterCorner(uint index,out uint id,out uint key) {
    DrawnCluster c=drawnClusters[index>>7];
    uint corner=index&127u,at=c.place.y+7u*corner;
    uint a=clusterWords[at],b=clusterWords[at+1u],tint=clusterWords[at+6u];
    id=c.place.x;
    key=c.place.z+corner;
    Input v;
    v.position=c.grid.xyz+c.grid.w*float3(uint3(a&0x1fffffu,(a>>21)|((b&0x3ffu)<<11),(b>>10)&0x1fffffu));
    v.normal=packedDirection(clusterWords[at+2u]);
    v.tangent=float4(packedDirection(clusterWords[at+3u]),(b>>31)!=0u ? -1. : 1.);
    v.uv=asfloat(uint2(clusterWords[at+4u],clusterWords[at+5u]));
    v.color=float4(uint4(tint&255u,(tint>>8)&255u,(tint>>16)&255u,tint>>24))/255.;
    v.posed=c.draw.w!=0u;
    v.before=v.position;
    [branch] if(v.posed) { // As skinVertices in skin.slang.
        CornerPose m=cornerPose(c.draw,corner,0);
        float3 x=m.x.xyz,y=m.y.xyz,z=m.z.xyz,yz=cross(y,z),zx=cross(z,x),xy=cross(x,y),n=v.normal,t=v.tangent.xyz;
        float flip=dot(x,yz)<0. ? -1. : 1.;
        float3 turned=(yz*n.x+zx*n.y+xy*n.z)*flip,along=x*t.x+y*t.y+z*t.z;
        float size=dot(turned,turned);
        if(size>1e-18) n=turned*rsqrt(size);
        along-=dot(n,along)*n;
        size=dot(along,along);
        if(size>1e-18) t=along*rsqrt(size);
        v.before=posedPoint(cornerPose(c.draw,corner,3),v.position);
        v.position=posedPoint(m,v.position);
        v.normal=n;
        v.tangent=float4(t,v.tangent.w*flip);
    }
    return v;
}
#endif

// Vulkan permits interpolating at the invocation's sample when sample shading
// is enabled. Request that location explicitly for the cutout inputs.
#if defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN) && defined(SAMPLE_CUTOUTS)
#define CUTOUT_SAMPLE sample
#else
#define CUTOUT_SAMPLE
#endif
struct Varying {
    float4 clip : SV_Position;
    float3 position : TEXCOORD0;
    float3 normal : TEXCOORD1;
    CUTOUT_SAMPLE float2 uv : TEXCOORD2;
    float4 tangent : TEXCOORD3;
    CUTOUT_SAMPLE float4 color : TEXCOORD4;
    nointerpolation uint id : TEXCOORD5;
#ifdef TRANSPORT
    float4 previous : TEXCOORD6;
    CUTOUT_SAMPLE float viewDepth : TEXCOORD7;
    // Keep the original value for material derivatives and explicit sample
    // interpolation. The extra attribute stays on the covered primitive.
    centroid float4 coveredTint : TEXCOORD9;
#if defined(SHADOW_PAGES) && !defined(CENTER_PAGES)
    // Keep pixel-centre derivatives and motion independent of coverage.
    centroid float3 sunReceiver : TEXCOORD8;
#endif
    // Vulkan links varyings by location. A baked host material can use the
    // stock vertex shader even when its fragment shader skips surface history.
#if defined(SURFACE_SAMPLES) || (defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN) && defined(BAKED_LIGHT))
#define CARRY_LEADING_VERTEX 1
    nointerpolation uint leadingVertex : TEXCOORD10;
#endif
#ifdef BAKED_LIGHT
    float4 baked : TEXCOORD11; // Bounce and the share of the sky. See baked.slang.
    float4 lamps : TEXCOORD12;
#endif
#endif
};
#undef CUTOUT_SAMPLE

Varying vertexOf(Input v,uint object,Transform vp) {
    Varying o;
    o.id=object;
    Instance a=instances[o.id];
#ifdef MATERIAL_VERTEX
    float3 before=moveVertex(v,a,o.id);
#endif
    o.position=a.world.apply(float4(v.position,1)).xyz;
#if !defined(WEB) && (defined(PRECISE_CAMERA) || defined(PAGE_CAST))
    // A one-ULP shift can change the winning face at a hard edge.
    // Constrain the world and camera operations that feed rasterisation.
    precise float4 clip=vp.apply(float4(o.position,1));
    o.clip=clip;
#else
    o.clip=vp.apply(float4(o.position,1));
#endif
    o.normal=a.normal.apply(float4(v.normal,0)).xyz;
    // A mirroring world transform turns the bitangent around, as skin.slang does for its poses.
    float mirror=dot(cross(a.world.x.xyz,a.world.y.xyz),a.world.z.xyz)<0?-1.:1.;
    o.tangent=float4(a.world.apply(float4(v.tangent.xyz,0)).xyz,v.tangent.w*mirror);
    o.uv=v.uv;
    o.color=v.color;
#ifdef TRANSPORT
    // SV_Position.w varies by target. Interpolate the original clip w explicitly.
    o.viewDepth=o.clip.w;
#if defined(SHADOW_PAGES) && !defined(CENTER_PAGES)
    o.sunReceiver=o.position;
#endif
    bool packed=motionPacked(o.id);
#ifdef CLUSTERS
    packed=packed&&!v.posed;
#endif
#ifdef MATERIAL_VERTEX
    o.previous=a.previous.apply(float4(before,1));
#else
#ifdef CLUSTERS
    o.previous=a.previous.apply(float4(packed?v.color.xyz:v.before,1));
#else
    o.previous=a.previous.apply(float4(packed?v.color.xyz:v.position,1));
#endif
#endif
    if(packed) o.color=vertexColor(v.color);
    o.coveredTint=o.color;
#ifdef CARRY_LEADING_VERTEX
    o.leadingVertex=0u;
#endif
#endif
    return o;
}
Varying vertex(Input v,uint instanceID,Transform vp) {
    return vertexOf(v,instanceID,vp);
}
// Semantic of the object index in programs that read no stream of object indices on Vulkan and WebGPU. Direct3D 12 always
// reads the stream, because SV_InstanceID starts at zero in each draw there.
#ifdef WEB
#define OBJECT_NUMBER SV_InstanceID
#else
#define OBJECT_NUMBER TEXCOORD6
#endif

struct Surface {
    float4 base;
    float3 n;
    float4 brush;
    float rough,metal,ao;
#ifdef LOBES
    Lobes lobe;
#endif
#ifdef BAKED_LIGHT
    float3 baked; // Scale of the stored bounce. See MaterialSurface::baked.
#endif
#ifdef MATERIAL
    float4 wetting; float height; // See MaterialSurface.
#endif
};
// The normal of the matte part of a surface, for light that comes from all sides.
#ifdef LOBES
float3 matteNormal(Surface s) {
    // The iris of an eye lies flat behind the cornea.
    [branch] if(s.lobe.iris>0)
        return unit(lerp(s.n,s.lobe.eyeX*s.lobe.relief.x+s.lobe.eyeY*s.lobe.relief.y+s.lobe.eyeZ*s.lobe.relief.z,s.lobe.iris));
    // Ambient light reaches hair from outside, also where the inner side of a lock shows past the outline of a head.
    return s.n*s.lobe.outer;
}
#else
#define matteNormal(s) (s).n // A macro, because a function would copy the surface in the stock programs.
#endif
// The normal and roughness that a screen reflection of this surface follows.
float3 mirrorNormal(Surface s) {
#ifdef LOBES
    if(s.lobe.coatMirror) return s.lobe.coatN;
#endif
    return s.n;
}
float mirrorRough(Surface s) {
#ifdef LOBES
    if(s.lobe.coatMirror) return max(.072,s.lobe.coatRough);
    if(s.lobe.hair>0) return 1.; // Strands have no mirror reflection.
#endif
    return s.rough;
}

// Keep the entry point's interpolation attributes out of helper structures in WGSL.
// The alpha of the ORM map scales the caller's copy of the emission, so a glow can follow a
// pattern. A map without alpha reads as one and leaves the emission even.
Surface readSurface(float2 uv,float4 color,float3 normal,float4 tangent,bool front,inout Instance a
#ifdef SAMPLE_CUTOUTS
                    ,float2 du=float2(0),float2 dv=float2(0)
#endif
) {
    Surface s;
#ifdef SAMPLE_CUTOUTS
    s.base=color;
    float4 maps=orm.SampleGrad(wrap,uv,du,dv);
    float3 m=normalMap.SampleGrad(wrap,uv,du,dv).xyz*2-1;
#else
#ifdef UPSCALE_CAMERA
    // Camera-only opt-in recipe. The planner supplies log2(render/output)-1;
    // shadows and light captures keep their original texture footprint.
    s.base=albedo.SampleBias(wrap,uv,frame.spare[0].x)*color*a.base;
    float4 maps=orm.SampleBias(wrap,uv,frame.spare[0].x);
    float3 m=normalMap.SampleBias(wrap,uv,frame.spare[0].x).xyz*2-1;
#else
    s.base=albedo.Sample(wrap,uv)*color*a.base;
    float4 maps=orm.Sample(wrap,uv);
    float3 m=normalMap.Sample(wrap,uv).xyz*2-1;
#endif
#ifdef PHOTOMETRIC
    // Resolve near-Nyquist normal detail before selecting the GGX lobe.
    // Take derivatives in uniform flow. The far mips already carry variance.
    float2 du=ddx(uv), dv=ddy(uv);
#endif
#endif
#ifdef PHOTOMETRIC
    float variation=0;
    [branch] if(holds(PART_RARE) && frame.reserved[1].z>0 && a.surface.z>0) {
        uint w,h;
        normalMap.GetDimensions(w,h);
        float2 pixels=float2(w,h);
        float footprint=max(dot(du*pixels,du*pixels),dot(dv*pixels,dv*pixels));
        [branch] if(footprint<6.25) {
            float3 mean=0;
            [unroll] for (int j=0;j<4;++j) {
                float2 sampleUV=uv+((j&1)!=0?.25:-.25)*du+((j&2)!=0?.25:-.25)*dv;
                mean+=unit(normalMap.SampleLevel(wrap,sampleUV,0).xyz*2-1);
            }
            mean*=.25;
            float weight=1-smoothstep(1.45,6.25,footprint);
            m=lerp(m,mean,weight);
            variation=weight*saturate(1-dot(mean,mean))*square(a.surface.z);
#ifdef LOBES
            // The relief of an iris does not make the cornea in front of it rough.
            if(front) variation*=1-irisShare(a.normal,uv);
#endif
        }
    }
#endif
#ifndef SAMPLE_CUTOUTS
    if(alphaCut(s.base.a,a)) discard;
#endif
    float3 n=unit(normal);
    float3 t=unit(tangent.xyz-n*dot(n,tangent.xyz));
    float3 b=cross(n,t)*tangent.w;
    s.n=unit(n*m.z+(m.x*t+m.y*b)*a.surface.z)*(front?1:-1);
    s.rough=saturate(a.surface.x*maps.g);
#ifdef PHOTOMETRIC
    // Split the residual over two slope axes. Preserve flat maps exactly.
    if(variation>1e-6)
        s.rough=sqrt(sqrt(saturate(square(square(s.rough))+min(.04,.5*variation))));
#endif
    s.metal=saturate(a.surface.y*maps.b);
    s.ao=maps.r;
#ifdef BAKED_LIGHT
    s.baked=1.;
#endif
#ifdef MATERIAL
    s.wetting=wettingShares(wettingOf(a));
    s.height=.5;
#endif
    a.emissive.rgb*=maps.a;
#ifdef LOBES
    s.lobe=readLobes(a.normal);
    lobeMaps(s.lobe,a.detail,uv);
#endif
    s.brush=materialBrush(a.detail,s.n,t,tangent.w*(front?1:-1));
#ifdef LOBES
#ifndef MATERIAL // hostSurface does it for the roughness that the host leaves.
    lobeBrush(s.rough,s.brush,s.lobe,a.detail);
#endif
    coatSurface(s.lobe,a.detail.z,s.rough,n,t,b,front?1.:-1.,uv,du,dv);
#endif
    return s;
}
#ifdef LOBES
// Refraction in an eye: the colour and relief of the iris point behind the cornea, seen along the refracted ray. Call
// it after readSurface. The eye's axes follow from the normal and the tangent, which skinning preserves, and from the
// shape of the cornea. `dx` and `dy` are the change of position over a pixel, taken like du and dv while derivatives
// are uniform.
void eyeSurface(inout Surface s,Instance a,float4 tint,float2 uv,float2 du,float2 dv,float3 dx,float3 dy,
                float3 normal,float4 tangent,bool front,float3 view) {
    // The back of a double-sided eye shows its texture without refraction.
    [branch] if(front && eyeStored(a.normal)) {
        float share=irisShare(a.normal,uv);
        [branch] if(share>0) {
            uint first=asuint(a.normal.w.x), second=asuint(a.normal.z.w), fourth=asuint(a.normal.w.w);
            float2 centre=irisPlace(a.normal).xy;
            float radius=irisPlace(a.normal).z;
            float2 p=(uv-centre)/radius;
            float4 cornea=float4(float(fourth&511u)*(2./511.),float(second&1023u)/1023.,
                                 float((second>>10)&1023u)/511.-1,float((second>>20)&1023u)/511.-1);
            float3 n=unit(normal), t=unit(tangent.xyz-n*dot(n,tangent.xyz));
            // Handedness of the texture axes, from the triangle itself. The sign of the tangent is not consistent
            // between files.
            float handed=(dot(cross(dx,dy),n)<0)!=(du.x*dv.y-du.y*dv.x<0) ? -1. : 1.;
            float3 b=cross(n,t)*handed;
            // The same three directions in the parametrization of the cornea.
            float3 up=corneaNormal(cornea,p), side=unit(float3(up.z,0,-up.x)), other=cross(up,side);
            Lobes l=s.lobe;
            l.iris=share;
            l.limbus=irisLimbus(a.normal);
            l.cornea=cornea;
            l.eyeX=t*side.x+n*up.x+b*other.x;
            l.eyeY=t*side.y+n*up.y+b*other.y;
            l.eyeZ=t*side.z+n*up.z+b*other.z;
            l.irisFrom=p;
            float2 px=du/radius, py=dv/radius;
            float2 mx=float2(dot(dx,l.eyeX),dot(dx,l.eyeY)), my=float2(dot(dy,l.eyeX),dot(dy,l.eyeY));
            l.irisSize=sqrt((dot(mx,mx)+dot(my,my))/max(dot(px,px)+dot(py,py),1e-12));
            float3 from=eyeAxes(l,view), way,unused;
            float2 at=throughCornea(cornea,l.ior,p,from,way,unused);
            // The footprint of the pixel on the iris. At a distance the eye is as small as the pixel.
            if(max(dot(px,px),dot(py,py))<.0625) {
                px=throughCornea(cornea,l.ior,p+px,from,way,unused)-at;
                py=throughCornea(cornea,l.ior,p+py,from,way,unused)-at;
            }
            float r=length(at);
            if(r>1) {
                // Past the rim the texture shows the rim, which does not change along the radius.
                at/=r;
                px=(px-at*dot(at,px))/r;
                py=(py-at*dot(at,py))/r;
                r=1;
            }
            l.irisAt=at;
            // A wider pupil compresses the iris.
            float pupil=float((first>>22)&255u)/255., painted=float((fourth>>9)&63u)/63., scale=1;
            if(pupil>0) {
                // Across the radius the texture shrinks by the scale, along it by the slope of the compression.
                float slope=r<pupil ? painted/pupil : (1-painted)/(1-pupil);
                scale=r<pupil ? slope : (painted+(r-pupil)*slope)/r;
                float along=(slope-scale)/max(r*r,1e-12);
                px=px*scale+at*(dot(at,px)*along);
                py=py*scale+at*(dot(at,py)*along);
            }
            float2 there=centre+at*(scale*radius);
            px*=radius;
            py*=radius;
            s.base.rgb=lerp(s.base.rgb,(albedo.SampleGrad(wrap,there,px,py)*tint*a.base).rgb,share);
            float3 m=normalMap.SampleGrad(wrap,there,px,py).xyz*2-1;
            l.relief=unit(float3(m.x*a.surface.z,m.y*a.surface.z*tangent.w*handed,max(m.z,.05)));
            // The cornea itself is smooth and does not scatter.
            l.scatter*=1-share;
            s.n=unit(lerp(s.n,n,share));
            s.metal*=1-share;
            s.brush.w=0;
            s.lobe=l;
        }
    }
}
// Hair: the direction of the strands and the curvature of the surface. Call it after readSurface. It writes the
// reflectance for uniform light into the base colour, so ambient light is evaluated as on a matte surface. The lamps
// need the depth of hair in front of the pixel, so litSurface leaves them out and hairLight adds them.
void hairSurface(inout Surface s,Instance a,float2 du,float2 dv,float3 dx,float3 dy,float3 bx,float3 by,
                 float3 normal,float4 tangent,inout bool front,float3 view) {
    [branch] if(s.lobe.hair>0) {
        // The winding of cards often disagrees with their normals. The normal defines the outer side, and the plane of
        // the card the visible side.
        float3 card=cross(dx,dy);
        bool shows=(dot(card,view)<0)==(dot(card,normal)<0);
        if(shows!=front) s.n=-s.n;
        front=shows;
        s.lobe.outer=front ? 1. : -1.;
        float3 n=unit(normal), t=unit(tangent.xyz-n*dot(n,tangent.xyz));
        // Handedness of the texture axes, from the triangle itself, as for an eye.
        float handed=(dot(cross(dx,dy),n)<0)!=(du.x*dv.y-du.y*dv.x<0) ? -1. : 1.;
        // The instance holds the way across the strands.
        float3 strand=cross(n,t)*(handed*a.detail.x)-t*a.detail.y;
        strand=unit(strand-s.n*dot(strand,s.n));
        // Change of the normal over a metre along the strand and beside it.
        float3 beside=cross(s.n,strand);
        float xx=dot(dx,dx), xy=dot(dx,dy), yy=dot(dy,dy), reach=s.lobe.hair*s.lobe.outer/max(xx*yy-xy*xy,1e-20);
        float2 a1=float2(dot(strand,dx),dot(strand,dy)), a2=float2(dot(beside,dx),dot(beside,dy));
        float3 turned=(bx*(yy*a1.x-xy*a1.y)+by*(xx*a1.y-xy*a1.x))*reach;
        float3 rolled=(bx*(yy*a2.x-xy*a2.y)+by*(xx*a2.y-xy*a2.x))*reach;
        s.lobe.turn=clamp(dot(turned,strand),-.5,.5);
        // In the direction of the view, as for the outer side, which keeps it continuous at the outline. Undefined from
        // straight above, where the mean is used.
        float2 way=float2(dot(view,strand),dot(view,beside));
        s.lobe.bend=clamp(s.lobe.outer*(dot(turned*way.x+rolled*way.y,strand*way.x+beside*way.y)+.025*(dot(turned,strand)+dot(rolled,beside)))
                          /(dot(way,way)+.05),0.,.5);
        s.lobe.strand=strand;
        s.lobe.hairColour=s.base.rgb;
        s.lobe.buried=-.6*log(clamp(s.ao,.02,1.));
        s.lobe.specular=0;
        s.lobe.coatRough=-1;
        [flatten] if(a.detail.w==0) s.base.rgb=hairEven(s.lobe,s.n,view);
        s.metal=0;
        s.brush.w=0;
    }
}
#endif
float3 litSurface(Surface s,Instance a,float3 view,float3 source) {
#ifdef LOBES
    [branch] if(s.lobe.hair>0) {
        scatterBack=0;
#ifdef SCATTER
        scatterLit=0;
#endif
        return 0;
    }
    return lobeBrdf(s.base.rgb,s.rough,s.metal,s.n,view,source,a.detail.z,s.brush,s.lobe);
#else
    return brdf(s.base.rgb,s.rough,s.metal,s.n,view,source,a.detail.z,s.brush);
#endif
}

#ifdef PHOTOMETRIC
// Integrate radiance across the pixel instead of broadening the directional
// specular tail twice. Each stratum selects the mip of its own footprint.
#ifdef RAYSYNAPSE_EXPERIMENTAL_SUN_FILTER
float3 integrateSun<let dim:int>(Surface s,Instance a,float3 normal,float4 tangent,float2 st,float2 du,float2 dv,bool front,float3 view,float3 source,bool plain) {
#else
float3 keyFootprint(Surface s,Instance a,float3 normal,float4 tangent,float2 st,float2 du,float2 dv,bool front,float3 view,float3 source
#ifdef SUN_ROWS
                    ,bool plain=false
#endif
) {
#endif
    float3 n=unit(normal);
    float3 t=unit(tangent.xyz-n*dot(n,tangent.xyz));
    float3 b=cross(n,t)*tangent.w;
    float3 sum=0;
#ifdef LOBES
    float3 back=0;
#endif
#ifdef SCATTER
    float3 lit=0;
#endif
#ifndef RAYSYNAPSE_EXPERIMENTAL_SUN_FILTER
    const int dim=5;
#endif
    du/=dim; dv/=dim;
#ifdef SUN_ROWS
    if(plain) a.detail.z=0.;
    // Independent texture pairs per iteration, still in row order.
    [loop] for (int row=0;row<dim;++row) [ForceUnroll] for (int col=0;col<dim;++col) {
        int j=row*dim+col;
#else
    [loop] for (int j=0;j<dim*dim;++j) {
#endif
        float2 uv=st+du*(float(j%dim)-.5*(dim-1))+dv*(float(j/dim)-.5*(dim-1));
        float3 m=normalMap.SampleGrad(wrap,uv,du,dv).xyz*2-1;
        s.n=unit(n*m.z+(m.x*t+m.y*b)*a.surface.z)*(front?1:-1);
        s.rough=saturate(a.surface.x*orm.SampleGrad(wrap,uv,du,dv).g);
        s.brush=
#ifdef SUN_ROWS
            plain?float4(0.):
#endif
            materialBrush(a.detail,s.n,t,tangent.w*(front?1:-1));
#ifdef LOBES
        lobeBrush(s.rough,s.brush,s.lobe,a.detail);
#endif
        sum+=litSurface(s,a,view,source);
#ifdef LOBES
        back+=scatterBack;
#endif
#ifdef SCATTER
        lit+=scatterLit;
#endif
    }
    // The light that lobeBrdf keeps apart covers the same footprint.
#ifdef LOBES
    scatterBack=back/(dim*dim);
#endif
#ifdef SCATTER
    scatterLit=lit/(dim*dim);
#endif
    return sum/(dim*dim);
}
#ifdef RAYSYNAPSE_EXPERIMENTAL_SUN_FILTER
float3 keyFootprint(Surface s,Instance a,float3 normal,float4 tangent,float2 st,float2 du,float2 dv,bool front,float3 view,float3 source,bool plain=false) {
    // At small internal scales, integrate one output pixel at this jitter
    // position. The other positions arrive over time through reconstruction.
    float2 extent=sunPixelScale(frame.finishBloom.w,frame.screen.xy,frame.reserved[2].zw);
    if(all(extent<=.68))
        return integrateSun<3>(s,a,normal,tangent,st,du*extent.x,dv*extent.y,front,view,source,plain);
    return integrateSun<5>(s,a,normal,tangent,st,du,dv,front,view,source,plain);
}
#endif
#endif

#ifdef SAMPLE_CUTOUTS
#include "strata.slang"
#endif

#ifdef MATERIAL
#include "material.slang"
#endif
