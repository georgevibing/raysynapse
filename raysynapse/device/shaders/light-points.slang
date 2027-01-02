// SPDX-License-Identifier: MIT
// The passes that fill light points (points.slang), between the depth of a view and its colour.
// PLACE picks the points. PROBES computes the light of the probes at each. SHADE searches the horizon around each and
// SMOOTH filters the noise of that search. A frame runs only the passes it needs.
#define LIGHT_POINTS 1
#define POINT_PLACE 1
#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
#include "vulkan-half.slang"
#endif
#include "horizon.slang"
#include "points.slang"
[[vk::binding(3,0)]] RWStructuredBuffer<uint> pointData : register(u0);

uint pointWord(int3 id) {
    uint3 layout=occlusion.layout.xyz;
    return layout.x+pointStride*((uint(id.z)*layout.z+uint(id.y))*layout.y+uint(id.x));
}
bool placeAt(int3 id,out Place place) {
    uint at=pointWord(id);
    return placeFrom(uint2(pointData[at],pointData[at+1u]),id.xy,place);
}

#ifdef PLACE
float3 faceAt(int2 px,float3 p) {
    float3 n=cross(tangent(px,p,int2(1,0),0.),tangent(px,p,int2(0,1),0.)),v=toEye(p);
    float size=length(n);
    // A lone pixel has no plane. It faces the viewer.
    n=size>1e-20?n/size:v;
    return dot(n,v)<0.?-n:n;
}
void place(int3 id,int k,float z,float3 n) {
    uint at=pointWord(id);
    pointData[at]=asuint(depthKey(z));
    pointData[at+1u]=encodeNormal(n)|(uint(k)<<16u)|0xfff00000u;
    pointData[at+10u]=f32tof16(1.)<<16u;
}
[shader("compute")][numthreads(8,8,1)]
void pointPass(uint3 group:SV_DispatchThreadID) {
    int3 id=int3(group);
    if(any(group.xy>=occlusion.layout.yz)) return;
    int2 corner=4*id.xy;
    // Pixels from the middle of the block outwards, as y * 4 + x.
    static const int outward[16]={5,6,9,10,1,2,4,7,8,11,13,14,0,3,12,15};
    float depths[16];
    int chosen=-1;
    [unroll] for(int i=0;i<16;++i) {
        int k=outward[i];
        int2 p=corner+int2(k&3,k>>2);
        depths[k]=all(p<extent())?depthAt(p):occlusion.depth.z;
        if(chosen<0 && !isSky(depths[k])) chosen=k;
    }
    int3 behind=int3(id.xy,1);
    pointData[pointWord(id)]=0u;
    pointData[pointWord(behind)]=0u;
    if(chosen<0) return;
    int2 px=corner+int2(chosen&3,chosen>>2);
    float3 p=positionAt(float2(px)+.5,depths[chosen]),n=faceAt(px,p);
    place(id,chosen,depths[chosen],n);
    // The first pixel off that plane represents the other surface. Without one, a plane at a grazing angle gets its
    // second point where the block extends farthest along it. The light of the probes varies along that distance, so
    // there the first point moves to the near end. A horizon search alone keeps the middle position, which is more
    // stable in motion.
    int other=-1;
    bool apart=false;
    float reach=.0025*dot(p,p);
    [loop] for(int j=0;j<16;++j) {
        int k=outward[j];
        if(isSky(depths[k])) continue;
        float3 to=positionAt(float2(corner+int2(k&3,k>>2))+.5,depths[k])-p;
        bool off=abs(dot(to,n))>pointReach;
        if(off || dot(to,to)>reach) {
            other=k;
            reach=dot(to,to);
        }
        apart=off;
        if(off) break;
    }
    if(other<0) return;
    bool ends=!apart && occlusion.depth.w>0.;
    if(ends) {
        int first=chosen;
        float nearest=dot(p,p),farthest=nearest;
        other=chosen;
        [loop] for(int j=0;j<16;++j) {
            int k=outward[j];
            if(isSky(depths[k])) continue;
            float3 to=positionAt(float2(corner+int2(k&3,k>>2))+.5,depths[k]);
            float away=dot(to,to);
            if(away<nearest) { nearest=away; first=k; }
            if(away>farthest) { farthest=away; other=k; }
        }
        px=corner+int2(first&3,first>>2);
        float3 start=faceAt(px,positionAt(float2(px)+.5,depths[first]));
        // At the edge of a surface the depth around a pixel gives no normal. Then the normal of the plane is used.
        place(id,first,depths[first],dot(start,n)<.9?n:start);
    }
    int2 to=corner+int2(other&3,other>>2);
    float3 facing=faceAt(to,positionAt(float2(to)+.5,depths[other]));
    if(ends && dot(facing,n)<.9) facing=n;
    place(behind,other,depths[other],facing);
}
#endif

#ifdef PROBES
// The bodies of body-shade.slang lie in the same buffer.
#define lightSet pointData
static const float PI=3.14159265;
float square(float t) { return t*t; }
float4 localRecord(uint at) { return asfloat(uint4(pointData[at],pointData[at+1u],pointData[at+2u],pointData[at+3u])); }
#include "body-shade.slang"
#include "diffuse-grid.slang"
// Use the camera traversal rules. A rest pose is not an occluder here.
#define FIELD_ONLY 1
#define POINT_SKY 1
#include "diffuse-rays.slang"
#undef POINT_SKY
#undef FIELD_ONLY
// A point influences pixels up to four pixels away. Under jitter a
// silhouette can cross an isolated sample at the edge of that footprint.
// Cover the sample and its neighbours with a quad. Compare the departures
// from the receiver plane to the width of one block at its depth. A slope
// keeps its full shadow, a wider gap reduces the projected area we trust.
float skySupport(Place place,float3 axis) {
    float depth=parallelView()?1.:dot(place.p,occlusion.forward.xyz);
    float span=4.*depth/occlusion.up.w;
    float gap=span;
    float2 bend=0.;
    float2 mixed=0.;
    static const int2 step[4]={int2(4,0),int2(-5,0),int2(0,4),int2(0,-5)};
    [loop] for(int j=0;j<4;++j) {
        int2 px=place.pixel+step[j];
        float4 depths=depthQuad(px);
        float rise=0.;
        float lowest=0.;
        [unroll] for(int k=0;k<4;++k) {
            int2 at=clamp(px+int2(k&1,k>>1),int2(0),extent()-1);
            if(!isSky(depths[k])) {
                float offset=dot(positionAt(float2(at)+.5,depths[k])-place.p,place.n);
                gap=max(gap,abs(offset));
                rise-=.25*offset;
                lowest=max(lowest,-offset);
            }
        }
        bend[j>>1]+=rise;
        // How much farther the lowest sample falls than the quad average.
        mixed[j>>1]=max(mixed[j>>1],lowest-max(rise,0.));
    }
    // A convex ridge can turn from facing away to facing the opening
    // under a fraction of a pixel of jitter. Opposite samples cancel
    // the slope. Estimate the second difference along the projected
    // opening, ignoring the mixed term, and fade across half a block.
    if(!parallelView()) axis-=place.p*(dot(axis,occlusion.forward.xyz)/max(depth,1.e-9));
    float2 projected=float2(dot(axis,occlusion.right.xyz),dot(axis,occlusion.up.xyz));
    float crest=dot(bend,projected*projected)/max(dot(projected,projected),1.e-9);
    float support=min(square(span/max(gap,1.e-9)),1.-smoothstep(.5*span,span,crest));
    return support*fieldRidgeSupport(crest,span,mixed);
}
// The probe may see the receiver and a skylight separately while a
// ceiling blocks the path between them. The ceiling can be off screen.
// Use the shared software tree even when probe capture uses inline queries.
float pointSkyTransmission(uint base,Place place,float3 axis,float mean,float narrow,float reach,float contrast,
                           out float blocked) {
    blocked=0.;
    float3 p=place.p+occlusion.eye.xyz,n=place.n;
    float size=length(axis);
    float3 d=axis/max(size,1.e-9);
    float tilt=dot(d,n);
    float width=fieldSkySpread(size,mean);
    float spacing=fieldSpacing(base,0u);
    float rim=fieldSkyRim(tilt,width,narrow,reach,spacing);
    float aperture=fieldAperture(tilt,width,mean,narrow,reach,spacing);
    float gap=0.;
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    // At a lobe's RMS angular boundary both ramps can vanish. Check a short extension
    // only where we can carry its result separately. Do not turn a miss into a shadow.
    [branch] if(occlusion.temporal.z>0. && rim<.001 && tilt>=width && tilt<width+.125 && pointData[base+3u]==0u) {
        float disk=fieldAperture(width+.125,width,mean,narrow,reach,spacing);
        gap=max(0.,disk*smoothstep(0.,.25,tilt)-aperture);
    }
#endif
    [branch] if(max(aperture,gap)>=.001) {
        float support=skySupport(place,d);
        aperture*=support;
        gap*=support;
    }
    bool regular=max(rim,aperture)>=.001;
    bool query=max(aperture,gap)>=.001;
    if((!regular && !query) || reach<=.02) return 1.;
    // A supported small aperture can be visible from just one probe.
    // Prefer the square-root blend there. A confirmed closer blocker
    // may still reduce it, without charging the same loss twice.
    float fallback=1.-aperture*contrast;
    float distance=reach*(query?fieldSkyCorner:.5);
    // A light change can discard the history that covered camera jitter.
    // Aim the aperture query from the unjittered pixel on this same plane.
    // Leave grazing faces, parallel views and all rim rays at their sample.
    [branch] if(query && !parallelView()) {
        float3 v=place.p,f=occlusion.forward.xyz;
        float3 centre=mul(occlusion.unproject,float4(0.,0.,.5,1.)).xyz;
        float3 delta=dot(v,f)*(f-centre/max(dot(centre,f),1.e-6));
        float cosEye=-dot(v+delta,n);
        if(cosEye>.25*length(v)) {
            float3 shift=delta+(v+delta)*(dot(delta,n)/cosEye);
            if(length(shift)<.01*reach) p+=shift;
        }
    }
    // A close-enough hit suffices for the aperture. Keep nearest hits for the rim.
    float3 unused;
    bool ignored;
    uint id=pointTrace(base,miss,p+.006*n,d,distance,query?256u:192u,
                       false,false,unused,ignored,query?reach:0.);
    // The closest hit found so far is an upper bound on the true distance.
    // A missed closer hit can only attenuate more. An unconfirmed query
    // keeps the interpolation estimate and contributes no ray shadow.
    if(id>=miss-1u && !(query && distance<reach*fieldSkyCorner)) return regular?fallback:1.;
    float ratio=distance/reach;
    float prior=min(fallback,fieldRimTransmission(rim,ratio));
    float original=regular?min(prior,fieldApertureTransmission(aperture,ratio,mean)):1.;
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_RIM
    // When the opening straddles the horizon, test its visible side as well
    // as its axis. A single obstruction cannot certify the rest of the lobe.
    // A miss, an inconclusive walk or another emitter keeps the original fit.
    // Apply the rim to the directional rows before interpolation. Only the
    // disjoint aperture extension below uses the extra visibility history.
    [branch] if(!query && id<miss-1u && ratio<.5 && occlusion.temporal.z>0. &&
                tilt>=.5*width && tilt<width && mean<1./64. && reach>4.*spacing &&
                pointData[base+3u]==0u && original>0.) {
        float3 across=n-tilt*d;
        float3 side=normalize(d+width*across/max(1.e-6,length(across)));
        float limit=.5*reach;
        uint other=pointTrace(base,miss,p+.006*n,side,limit,192u,false,true,unused,ignored);
        if(other<miss-1u) {
            float disk=fieldSkyRim(tilt,2.*width,narrow,reach,spacing);
            float trust=(1.-smoothstep(1./128.,1./64.,mean))*skySupport(place,d);
            float tighter=fieldRimTransmission(lerp(rim,disk,trust),ratio);
            original=min(original,tighter);
        }
    }
#endif
    if(id<miss-1u && gap>0. && original>0.) {
        float tighter=min(prior,fieldApertureTransmission(min(1.,aperture+gap),ratio,mean));
        blocked=saturate(1.-tighter/original);
    }
#endif
    return original;
}
// A nearby hit could itself be the source of the reflection. Check only
// the visible depth along the mean direction and take at most half away.
// Start at the actual depth sample so the projection follows camera jitter.
float pointBounceTransmission(float3 p,float3 n,float2 pixel,float3 axis,float narrow,float reach,float trust) {
    float3 d=axis/max(length(axis),1.e-9);
    float confidence=trust*smoothstep(.25,.65,narrow)*smoothstep(0.,.25,dot(d,n));
    if(confidence<.001 || reach<=.02) return 1.;
    float3 forward=occlusion.forward.xyz;
    float depth=dot(p,forward),along=dot(d,forward);
    float3 tangent=parallelView()?d:d-p*(along/max(.0001,depth));
    float2 projected=float2(dot(tangent,occlusion.right.xyz),-dot(tangent,occlusion.up.xyz))*occlusion.up.w;
    float bias=.005+.001*depth;
    float screen=0.;
    [loop] for(int j=1;j<=8;++j) {
        float t=reach*float(j)/16.;
        float z=depth+t*along;
        if(z<=.001) break;
        float2 at=pixel+projected*(t/(parallelView()?1.:z));
        if(any(at<0.)||any(at>=occlusion.size.xy)) break;
        float hit=depthAt(int2(at));
        if(isSky(hit)) continue;
        float3 delta=positionAt(float2(int2(at))+.5,hit)-p;
        float gap=t*along-dot(delta,forward);
        screen=max(screen,fieldScreenBlocker(gap,dot(delta,n),bias,reach,float(j)/16.));
    }
    return 1.-.5*confidence*screen;
}
[shader("compute")][numthreads(8,8,1)]
void pointPass(uint3 group:SV_DispatchThreadID) {
    int3 id=int3(group);
    Place place;
    if(any(group.xy>=occlusion.layout.yz) || !placeAt(id,place)) return;
    FieldPoint point;
    uint base=uint(occlusion.depth.w);
    float3 p=place.p+occlusion.eye.xyz;
    FieldLight light=fieldLight(base,p,place.n,toEye(place.p),point);
    uint at=pointWord(id);
    float3 lobe=float3(dot(point.x.rgb,fieldGrey),dot(point.y.rgb,fieldGrey),dot(point.z.rgb,fieldGrey));
    float trust=fieldReflectionTrust(pointData[base+10u]);
    float bounce=pointBounceTransmission(place.p,place.n,float2(place.pixel)+.5,lobe,point.shape.x,point.reach,trust);
    float blocked;
    float sky=pointSkyTransmission(base,place,float3(point.x.w,point.y.w,point.z.w),point.mean.w,point.shape.y,point.reach,point.skyContrast,blocked);
    // As with the range fit, fade the single direction out for sampled lamps.
    float4 mask=float4(lerp(bounce,1.,smoothstep(0.,.0625,point.shape.z)).xxx,sky);
    float4 rows[4]={point.mean*mask,point.x*mask,point.y*mask,point.z*mask};
    [unroll] for(uint i=0u;i<4u;++i) {
        // Half floats hold up to 65504. Clamped below that, because a larger value would become infinity.
        uint4 h=f32tof16(clamp(rows[i],-65000.,65000.));
        pointData[at+2u+2u*i]=h.x|(h.y<<16u);
        pointData[at+3u+2u*i]=h.z|(h.w<<16u);
    }
    uint3 form=uint3(saturate(float3((point.shape.xy+.5)/1.5,point.shape.z))*float3(2047.,2047.,1023.)+.5);
    pointData[at+12u]=form.x|(form.y<<11u)|(form.z<<22u);
    float rest=light.rest/max(dot(light.bounce,float3(.2126,.7152,.0722)),1.e-9);
    pointData[at+10u]=f32tof16(clamp(rest,0.,65000.))|(f32tof16(1.)<<16u);
    float panels=1.;
    [branch] if(gatherShade(p)) panels=shadePanels(base,p,place.n);
    float4 hue=float4(light.lamp/max(max(light.lamp.x,max(light.lamp.y,light.lamp.z)),1.e-9),panels);
    uint4 code=uint4(round(255.*sqrt(saturate(hue))));
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    // No emitters means black lamp RGB. Retain the high byte for body visibility.
    if(blocked>0. && all(code.xyz==0u)) code.x=f32tof16(blocked);
#endif
    pointData[at+11u]=code.x|(code.y<<8u)|(code.z<<16u)|(code.w<<24u);
}
#endif

#ifdef SHADE
[shader("compute")][numthreads(8,8,1)]
void pointPass(uint3 group:SV_DispatchThreadID) {
    int3 id=int3(group);
    Place place;
    if(any(group.xy>=occlusion.layout.yz) || !placeAt(id,place)) return;
    // The second point of a block looks in other directions than the first.
    float2 noise=noiseAt(id.xy+int2(id.z,2*id.z));
    float open=horizonOpen(float2(place.pixel)+.5,place.p,place.n,toEye(place.p),noise);
    uint at=pointWord(id)+1u;
    pointData[at]=(pointData[at]&0xfffffu)|(uint(round(saturate(.5*open)*4095.))<<20u);
}
#endif

#ifdef SMOOTH
[shader("compute")][numthreads(8,8,1)]
void pointPass(uint3 group:SV_DispatchThreadID) {
    int3 id=int3(group);
    int2 blocks=int2(occlusion.layout.yz);
    Place place;
    if(any(id.xy>=blocks) || !placeAt(id,place)) return;
    float sum=0.,weights=0.;
    [loop] for(int k=0;k<50;++k) {
        int2 d=int2((k>>1)%5,(k>>1)/5)-2;
        int3 other=int3(id.xy+d,k&1);
        Place near;
        if(any(other.xy<0) || any(other.xy>=blocks) || !placeAt(other,near)) continue;
        float w=pointBeside(place,near,d);
        sum+=w*float(pointData[pointWord(other)+1u]>>20u);
        weights+=w;
    }
    float open=weights>0.?min(1.,sum/weights*(2./4095.)):1.;
    uint at=pointWord(id)+10u;
    pointData[at]=(pointData[at]&0xffffu)|(f32tof16(open)<<16u);
}
#endif
