// Include after mesh.slang and, for ray queries, queries.slang.
// Matches engine/render/lights.hpp. Keep clear of the DXR texture table.
[[vk::binding(5,0)]] StructuredBuffer<uint> lightSet : register(t0, space1);

float4 localRecord(uint offset) {
    return asfloat(uint4(lightSet[offset],lightSet[offset+1],lightSet[offset+2],lightSet[offset+3]));
}
#include "body-shade.slang"
#if defined(SHADOW_PAGES) && !defined(BARE_CAMERA)
// How much of up to four lamps contact-shadows.slang takes from this pixel. See lampContacts.
static float4 lampDark=0.,lampKeep=1.;
static float3 lampSmooth=0.; // The normal between the corners of the triangle.
static bool lampRays=false;  // Rays looked from this pixel. Glass, thin lines and mirrors ask the shadow map.
float lampContact(uint id,float3 face,float3 toLight) {
    if(!holds(PART_CONTACT_LAMPS)) return 1.;
    float4 own=float4(frame.contactLamps==float4(float(id)));
    float dark=dot(own,lampDark);
#ifndef WEB
    [branch] if(lampRays) {
        float strength=dot(own,frame.contactStrengths);
        dark=strength-(strength-dark)*turned(face,lampSmooth,toLight);
    }
#endif
    return 1.-dark;
}
// How much of a lamp's shadow is still that of its map, where rays took over the rest.
float lampMap(uint id) {
#ifdef WEB
    return 1.;
#else
    return 1.-dot(float4(frame.contactLamps==float4(float(id))),1.-lampKeep);
#endif
}
#endif

float3 localContribution(uint id,Surface s,Instance a,float3 view,float3 position,
                         float3 narrowOffset,float3 eye,float3 geometricNormal,bool simple=false,float contact=0.) {
    uint offset=8u+16u*id;
    float4 point=localRecord(offset);
    // Only squared-chord spots use a reconstructed receiver.
    // Subtract the eye before the pixel offset. Preserve both operations:
    // rounding the receiver in world space loses subpixel precision.
#ifndef WEB
    precise
#endif
    float3 relative=(point.xyz-eye)-narrowOffset;
    float3 delta=(simple || lightSet[offset+14]!=0u) ? relative : point.xyz-position;
    float dist2=dot(delta,delta);
    if(dist2<=0 || (point.w>0 && dist2>=point.w)) return 0;
    float3 direction=delta*rsqrt(dist2);
    float cosine=dot(s.n,direction);
#ifdef LOBES
    // A coat with its own normal can face a lamp that the bumps below it do not. So can the far side of a
    // cornea, through which light reaches the iris here.
    // A scattering surface takes light past its shadow edge, and through a thin body from behind.
    if(cosine<=0 && !(s.lobe.coatRough>=0 && a.detail.z>0 && dot(s.lobe.coatN,direction)>0) &&
       !(s.lobe.scatter>0 && (s.lobe.depth>0 || cosine>-s.lobe.spread.x)) &&
       !(s.lobe.iris>0 && dot(s.lobe.eyeZ,direction)>=-.2) && !(s.lobe.hair>0)) return 0;
    cosine=max(0.,cosine);
#else
    if(cosine<=0) return 0;
#endif
    // Most frames have no lamp that leaves out a layer, and read nothing here.
    [branch] if(frame.radiance.w>0. && (lightLayers(a)&~(lightSet[offset+15]>>16u))==0u) return 0;
#ifdef BAKED_LIGHT
    // A closed lamp costs nothing beyond this point.
    uint channel=lightSet[offset+15]&255u;
    float open=channel==0u ? 1. : bakedLamps[channel-1u];
    if(open<=0) return 0;
#endif
    float4 power=localRecord(offset+4);
    float weight=1/max(power.w,dist2);
#ifdef BAKED_LIGHT
    weight*=open;
#endif
    // Finite sources end with a smooth quartic window. Unbounded lights
    // retain physical falloff and are included in every depth slice.
    if(point.w>0) weight*=square(saturate(1-square(dist2/point.w)));
    float4 cone=localRecord(offset+8);
    if(simple || cone.w>-1) {
        float3 ramp=localRecord(offset+12).xyz;
        // |axis - ray|^2 = 4 sin^2(theta/2). The ray points away from
        // the light, so negate the receiver-to-light direction here.
        float3 chord=direction+cone.xyz;
        float falloff=(simple || ramp.z>0) ? (ramp.y-dot(chord,chord))*ramp.z :
                                 (dot(-direction,cone.xyz)-cone.w)*ramp.x;
        weight*=square(saturate(falloff));
        if(weight<=0) return 0;
    }
    if(holds(PART_RARE) && frame.reserved[0].y==1) return power.xyz*(weight*cosine);
    // Bodies near this point, unless the lamp has a shadow of its own.
    [branch] if(bodyPass && shadeRoot!=0u) {
        bool shadowed=false;
#ifdef SHADOW_PAGES
        shadowed=holds(PART_LAMP_PAGES) && frame.reserved[2].x>0 && frame.filterData.w>=0 && shadowTable[8u+id]!=0u;
#elif defined(RAY)
        shadowed=frame.reserved[0].z==1 && frame.filterData.w>=0;
#endif
        if(!shadowed) weight*=shadeLamp(position,direction,sqrt(dist2));
        if(weight<=0) return 0;
    }
#ifdef REFLECT
    // A mirror sees a blocker only in the specular direction. Do not
    // extend that observation to lights on the other side of the object.
    if(contact>0.) weight*=1.-contact*smoothstep(.5,.95,dot(direction,reflect(-view,mirrorNormal(s))));
#endif
#ifdef LOBES
    [branch] if(s.lobe.hair>0) {
        float deep=hairGuess(s.lobe,s.n,direction);
#if defined(SHADOW_PAGES) && !defined(BARE_CAMERA)
        if(holds(PART_LAMP_PAGES) && !simple) deep=hairPages(id,position,geometricNormal,direction,deep);
#endif
        return power.xyz*weight*hairLight(s.lobe,s.rough,s.n,view,direction,deep/s.lobe.hair);
    }
    float3 lit=litSurface(s,a,view,direction);
    // Light through a thin body has a shadow of its own, on the far side.
    float3 back=scatterBack;
#if defined(SHADOW_PAGES) && !defined(BARE_CAMERA)
    [branch] if(holds(PART_LAMP_PAGES) && !simple && any(back>0)) {
        float3 at=position, facing=geometricNormal;
        scatterFar(s.lobe,direction,at,facing);
        // Seen from there the lamp stands a little elsewhere.
        back*=pageVisibility(id,at,facing,unit(delta-(at-position)),true,frame.reserved[3].z>0 && lightSet[offset+14]!=0u,at-position-delta);
    }
#endif
    back*=power.xyz*weight;
    float3 receiver=position;
    scatterReceiver(s.lobe,direction,position,geometricNormal);
    receiver=position-receiver-delta;
#endif
#ifdef SHADOW_PAGES
#ifdef SAMPLE_CUTOUTS
    // Opacity, cone and shadow must refer to the same covered site.
    bool sampled=lightSet[offset+14]!=0u;
    float touch=lampContact(id,geometricNormal,direction);
    [branch] if(touch>0.) touch=min(pageVisibility(id,position,geometricNormal,direction,true,sampled,-delta),touch);
    weight*=touch;
#elif !defined(BARE_CAMERA)
    if(holds(PART_LAMP_PAGES) && !simple) {
        bool corrected=frame.reserved[3].z>0 && lightSet[offset+14]!=0u;
        // The darker of the two. The map has nothing to add where contact shadows leave no light.
        float touch=lampContact(id,geometricNormal,direction);
#ifdef LOBES
        float3 gap=receiver;
#else
        float3 gap=-delta;
#endif
        float kept=lampMap(id);
        [branch] if(touch>0. && kept>0.) {
            float shown=pageVisibility(id,position,geometricNormal,direction,true,corrected,gap);
            touch=kept<1.?touch-kept*(1.-shown):min(shown,touch);
        }
        weight*=touch;
    }
#endif
#elif defined(RAY)
    if(frame.reserved[0].z==1 && frame.filterData.w>=0) {
        float3 hit=position;
#ifdef SAMPLE_CUTOUTS
        if(lightSet[offset+14]!=0u) hit=eye+narrowOffset;
#else
        if(frame.reserved[3].z>0 && lightSet[offset+14]!=0u) hit=eye+narrowOffset;
#endif
        float3 origin=hit+geometricNormal*max(frame.filterData.z,.0001);
        float3 ray=point.xyz-origin;
        weight*=visibility(origin,unit(ray),length(ray));
    }
#endif
#ifdef LOBES
#ifdef SCATTER
    scatterLamps+=power.xyz*weight*scatterLit;
#endif
    return power.xyz*weight*lit+back;
#else
    return power.xyz*weight*litSurface(s,a,view,direction);
#endif
}

float3 localLights(Surface s,Instance a,float3 view,float3 position,float3 narrowOffset,float3 eye,
                   float2 pixel,float viewDepth,float sampleDepth,float3 geometricNormal=float3(0),
                   bool simple=false,float contact=0.) {
    uint count=lightSet[0];
    if(count==0u) return 0;
    uint stride=lightSet[1];
    // Most lists have tiles, none of them overfull, and one grid for every depth.
#ifdef SAMPLE_CUTOUTS
    const bool general=true;
#else
    bool general=holds(PART_LAMP_LISTS);
#endif
#ifdef REFLECT
    // The light array and shadow pages are shared. The main eye's tile
    // bounds cannot cull lights for a different eye.
    if(holds(PART_REFLECT) && frame.occlusion.y==-2.) stride=0u;
#endif
    uint first=0u, end=(count+31u)>>5u;
    uint tile=0u, depth=0u, sampleSlice=0u;
    if(!general || stride!=0u) {
        uint2 size=uint2(lightSet[2],lightSet[3]);
        uint shift=lightSet[4];
        uint2 coord=min(uint2(pixel)>>uint2(shift),size-1u);
        tile=lightSet[6]+stride*(coord.x+coord.y*size.x);
        uint span=lightSet[tile];
        // An over-limit tile evaluates every light in source order.
        if(general && span==0xffffffffu) {
            tile=0u;
        } else {
            // Check overflow on the primary tile first. Only use the tighter
            // tile when both receivers are beyond the split.
            float split=asfloat(lightSet[7]);
            bool farTile=general && split>0. && viewDepth>=split;
            farTile=farTile && sampleDepth>=split;
            if(farTile) {
                tile+=stride*(size.x*size.y+(lightSet[5]!=0u?256u:0u));
                span=lightSet[tile];
            }
            first=span&255u;
            end=(span>>8u)&255u;
            if(lightSet[5]!=0u) {
                uint bin=clamp(asuint(max(0.,viewDepth))>>20u,936u,1191u)-936u;
                depth=lightSet[5]+bin*stride;
                uint z=lightSet[depth];
                uint lo=z&255u, hi=(z>>8u)&255u;
                // A reconstructed receiver may be in a different bin.
                // Keep both bins in ascending ID order without duplicates.
                uint other=clamp(asuint(max(0.,sampleDepth))>>20u,936u,1191u)-936u;
                if(general && other!=bin) {
                    sampleSlice=lightSet[5]+other*stride;
                    uint h=lightSet[sampleSlice];
                    lo=min(lo,h&255u);
                    hi=max(hi,(h>>8u)&255u);
                }
                first=max(first,lo);
                end=min(end,hi);
            }
        }
    }
    // Bound the sphere of either receiver. The primary distance d and
    // participating distance r satisfy d^2 <= 33/32*r^2 + 33*L^2.
    // Include coordinate cancellation and arithmetic margins before culling.
    float3 envelope=abs((eye+narrowOffset)-position)
                   +3.814697265625e-6*(abs(eye)+abs(narrowOffset)+abs(position));
    float pad=34.*dot(envelope,envelope);
    float3 sum=0;
    [loop] for(uint word=first;word<end;++word) {
        uint bits=0xffffffffu;
        if(!general || tile!=0u) {
            bits=lightSet[tile+1u+word];
            if(depth!=0u) {
                uint mask=lightSet[depth+1u+word];
                if(sampleSlice!=0u) mask|=lightSet[sampleSlice+1u+word];
                bits&=mask;
            }
        } else if(stride==0u || (word+1u==end && (count&31u)!=0u)) {
            // The reference and grid-size fallback remain fully scalar.
            if(word+1u==end) bits>>=31u-((count-1u)&31u);
        } else {
            // Full word of an overflowing tile. Visit all 32 IDs.
            bits=0u;
            [loop] for(uint j=0u;j<32u;j+=8u) {
                uint keep=0u;
                [ForceUnroll] for(uint k=0u;k<8u;++k) {
                    float4 p=localRecord(8u+16u*(32u*word+j+k));
                    float3 v=p.xyz-position;
                    uint reject=uint(p.w>0)&uint(dot(v,v)>1.032*p.w+pad);
                    keep|=(reject^1u)<<k;
                }
                bits|=keep<<j;
            }
        }
        [loop] while(bits!=0u) {
            uint id=32u*word+uint(firstbitlow(bits));
            bits&=bits-1u;
            sum+=localContribution(id,s,a,view,position,narrowOffset,eye,geometricNormal,simple,contact);
        }
    }
    return sum;
}
