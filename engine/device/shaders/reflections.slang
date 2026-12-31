// Trace the last resolved frame in its original unjittered camera. Its alpha stores
// axial depth in metres. A moving source is one frame late. See docs/reflections.md.
// The programs that know the weather ask whether water lies on surfaces. All others have none of its code.
#if defined(OPEN_AIR) || defined(WEATHER)
#define REFLECT_WATER 1
#define REFLECT_WET (reflection.march.y<0.)
#define REFLECT_THIN reflection.limits.z // What passes behind a surface, water or not.
#else
#define REFLECT_THIN thickness
#endif
struct ReflectionConstants {
    Transform source;     // World to the previous unjittered clip space.
    float4 eye;           // xyz previous eye, w 1 / previous pre-exposure.
    float4 forward;       // xyz previous forward, w frame index for the step dither.
    float4 limits;        // x strength (0 = no source), y max distance m, z thickness m, w max roughness.
    float4 march;         // x steps, y refinements, negative while water lies on surfaces, z edge fade, w pyramid levels.
    float4 currentEye;     // w 1 for orthographic projection.
    float4 currentForward; // w 0 single, 1 temporal, 2 temporal with resolved mirror.
    uint4 viewport;        // xy active scene dimensions, zw output dimensions.
    float4 plane, center, tangent, bitangent;
    float4 mirror;          // xy active dimensions, inverse exposure, strength.
};
[[vk::binding(2,0)]] Texture2D<float4> reflectHistory : register(t2);
[[vk::binding(3,0)]] Texture2D<float4> reflectPyramid : register(t3);
[[vk::binding(4,0)]] ConstantBuffer<ReflectionConstants> reflection : register(b0);
[[vk::binding(5,0)]] SamplerState reflectClamp : register(s0);

[[vk::binding(7,0)]] Texture2D<float4> depthRange : register(t4);

struct ReflectionHit {
    float2 pixel;
    float travelled; // Share of maxDistance, negative for a miss.
    float lengthPixels;
    float confidence; // 1 at the surface, falling to 0 at thickness behind it.
};

float reflectDither(float2 pixel,float frame) {
    // Interleaved gradient noise (Jimenez 2014), shifted each frame, for whole pixels. It counts in steps of 2^-32, where
    // the overflow is the wanted fraction. As a float its last digit, which each compiler rounds in its own way, grew
    // 2,400 times on the way to the angle of a ray.
    uint at=288237660u*uint(pixel.x)+25070368u*uint(pixel.y)+1750839832u*uint(frame)+156654014u;
    return float(((at>>11)*108509u)>>8)/16777216.;
}
float reflectDepth(float2 p,float2 extent) {
    int2 q=clamp(int2(floor(p)),int2(0),int2(extent)-1);
    return reflectHistory.Load(int3(q,0)).a;
}

float reflectRayDepth(float z0,float z1,float k0,float k1,float s) {
    return (z0+(z1-z0)*s)/(k0+(k1-k0)*s);
}

// Estimate the thickness of a compact occluder from its connected depth span.
// Walk pairs of texels along the projected major axis. Stop when the entire
// pair has stepped out of the depth interval. A continuous or open silhouette
// keeps the caller's bound. The depth extent is never below the measured one.
float localThickness(float2 p,float d,float2 extent,float2 delta,float limit) {
    float3 row=float3(reflection.source.x.y,reflection.source.y.y,reflection.source.z.y);
    float pitch=2.*(reflection.source.w.w==1. ? 1. : d)/max(.0001,extent.y*length(row));
    if(pitch*2.>=limit) return limit;
    int2 cell=int2(p*.5), end=(int2(extent)+1)/2;
    int2 axis=abs(delta.x)>abs(delta.y)?int2(1,0):int2(0,1);
    float farthest=d;
    int width=2;
    for(int side=-1;side<=1;side+=2) {
        [loop] for(int step=1;step<=8;step++) {
            int2 at=cell+axis*(side*step);
            if(any(at<0) || any(at>=end)) return limit;
            float2 span=depthRange.Load(int3(at,0)).rg;
            if(span.y==0 || span.x>d+limit || span.y<d-limit) break;
            if(span.y<=d+limit) farthest=max(farthest,span.y);
            width+=2;
            if(float(width)*pitch>=limit || step==8) return limit;
        }
    }
    return min(limit,max(float(width)*pitch,farthest-d));
}

#ifdef REFLECT_WATER
// How far something reaches behind the pixel that shows it, for a ray from wet ground. Mirrors detail::reflectionDepth.
float reflectDeep(float2 p,float d,float2 extent,float most) {
    float3 row=float3(reflection.source.x.y,reflection.source.y.y,reflection.source.z.y);
    float pitch=4.*(reflection.source.w.w==1. ? 1. : d)/max(.0001,extent.y*length(row));
    int2 cell=int2(p*.5), end=(int2(extent)+1)/2;
    float narrow=.7;
    [loop] for(int axis=0;axis<2;axis++) {
        float cells=1;
        [loop] for(int side=-1;side<=1;side+=2) {
            float last=d, reach=0;
            [loop] for(int step=1;step<=64;step*=2) {
                int2 at=cell+(axis==0 ? int2(side*step,0) : int2(0,side*step));
                if(any(at<0) || any(at>=end)) break;
                float2 span=depthRange.Load(int3(at,0)).rg;
                float slack=.1+2.*float(step)*pitch;
                if(span.y==0 || span.x>last+slack || span.y<last-slack) break;
                last=clamp(last,span.x,span.y);
                reach=1.5*float(step)-.5;
            }
            cells+=reach;
        }
        narrow=min(narrow,cells*pitch);
    }
    return min(most,lerp(narrow,most,smoothstep(.2,.7,narrow)));
}
// How far behind a surface a ray may still end.
float reflectReach() { return REFLECT_WET ? max(reflection.limits.z,3.) : reflection.limits.z; }
#endif

ReflectionHit reflectionMarch(float3 origin,float3 direction,float2 extent,float dither,uint steps) {
    ReflectionHit none;
    none.pixel=0;
    none.travelled=-1;
    none.lengthPixels=0;
    none.confidence=0;
    const float wMin=1e-3;
    float len=reflection.limits.y;
    float4 c0=reflection.source.apply(float4(origin,1));
    float4 c1=reflection.source.apply(float4(origin+direction*len,1));
    if(!(c0.w>wMin)) return none;
    if(c1.w<wMin) {
        // Stop at the previous eye plane: beyond it the projection folds over.
        len*=(c0.w-wMin)/(c0.w-c1.w);
        c1=reflection.source.apply(float4(origin+direction*len,1));
    }
    float2 p0=(c0.xy/c0.w*float2(.5,-.5)+.5)*extent;
    float2 p1=(c1.xy/c1.w*float2(.5,-.5)+.5)*extent;
    // Homogeneous interpolation: 1/w and depth/w are linear across the image, in both projections.
    float k0=1/c0.w, k1=1/c1.w;
    float3 eye=reflection.eye.xyz, forward=reflection.forward.xyz;
    float z0=dot(origin-eye,forward)*k0, z1=dot(origin+direction*len-eye,forward)*k1;
    float2 delta=p1-p0;
    float sEnd=1;
    [unroll] for(int a=0;a<2;a++) {
        if(delta[a]>0 && p1[a]>extent[a]) sEnd=min(sEnd,(extent[a]-p0[a])/delta[a]);
        if(delta[a]<0 && p1[a]<0) sEnd=min(sEnd,-p0[a]/delta[a]);
    }
    float span=max(abs(delta.x),abs(delta.y));
    float pixels=span*sEnd;
    if(!(pixels>=1) || !(sEnd>0)) return none;
#ifdef REFLECT_WATER
    uint refinements=REFLECT_WET ? uint(-reflection.march.y) : uint(reflection.march.y);
    if(REFLECT_WET) steps=min(steps,uint(ceil(pixels))); // Never two in one pixel.
#else
    uint refinements=uint(reflection.march.y);
#endif
    float s0=min(sEnd,1.5/pixels*sEnd);
    float stride=(sEnd-s0)/float(steps);
#ifdef REFLECT_WATER
    float thickness=reflectReach();
#else
    float thickness=reflection.limits.z;
#endif
    // The stored depth is the jittered sample of a whole texel. Near grazing the ray must pass a
    // surface by what its own depth changes over 1.5 pixels, at most half the thickness.
    float perPixel=(sEnd-s0)/pixels;
    float previous=s0;
    float previousRay=reflectRayDepth(z0,z1,k0,k1,s0);
    [loop] for(uint i=0;i<steps;i++) {
        float s=s0+stride*(float(i)+dither);
        float ray=reflectRayDepth(z0,z1,k0,k1,s);
        float d=reflectDepth(p0+delta*s,extent);
        float bias=d*(1./512);
        float margin=min(.5*REFLECT_THIN,abs(reflectRayDepth(z0,z1,k0,k1,min(sEnd,s+1.5*perPixel))-ray));
        // A crossing (McGuire and Mara 2014): over the step the ray reaches the surface and is
        // not yet thickness behind it.
        if(d>0 && max(previousRay,ray)>=d-bias+margin && min(previousRay,ray)<=d+thickness+bias) {
            float lo=previous, hi=s;
            [loop] for(uint r=0;r<refinements;r++) {
                float mid=.5*(lo+hi);
                float m=reflectDepth(p0+delta*mid,extent);
                if(m>0 && reflectRayDepth(z0,z1,k0,k1,mid)>=m-m*(1./512)) hi=mid;
                else lo=mid;
            }
            // Exact at the refined sample: outside [surface, surface + thickness] the ray passed
            // behind something, so the march goes on. Confidence falls across the window
            // (FidelityFX SSSR), from the grazing margin on: within it the sample is as close as
            // the stored depth can tell.
            float h=reflectDepth(p0+delta*hi,extent);
            float behind=reflectRayDepth(z0,z1,k0,k1,hi)-h;
#ifdef REFLECT_WATER
            float hiRay=reflectRayDepth(z0,z1,k0,k1,hi);
            float from=min(.5*REFLECT_THIN,abs(reflectRayDepth(z0,z1,k0,k1,min(sEnd,hi+1.5*perPixel))-hiRay));
            float bound=thickness;
            if(REFLECT_WET) {
                if(h>0 && behind>from) bound=reflectDeep(p0+delta*hi,h,extent,thickness);
            } else if(behind>0) bound=localThickness(p0+delta*hi,h,extent,delta,thickness);
#else
            float bound=behind>0 ? localThickness(p0+delta*hi,h,extent,delta,thickness) : thickness;
#endif
            if(!(h>0) || behind<-h*(1./512) || behind>bound+h*(1./512)) {
                previous=s;
                previousRay=ray;
                continue;
            }
            ReflectionHit result;
#ifndef REFLECT_WATER
            float hiRay=reflectRayDepth(z0,z1,k0,k1,hi);
            float from=min(.5*thickness,abs(reflectRayDepth(z0,z1,k0,k1,min(sEnd,hi+1.5*perPixel))-hiRay));
#endif
            result.confidence=1-smoothstep(from,max(from+.000001,bound),behind);
            result.pixel=p0+delta*hi;
            float k=k0+(k1-k0)*hi;
            result.travelled=hi*k1/k*len/reflection.limits.y;
            result.lengthPixels=span*hi;
            return result;
        }
        previous=s;
        previousRay=ray;
    }
    return none;
}

// Min/max traversal for a stable, sharp ray. Coarse cells can reject a segment only when
// their entire depth interval is out of reach.
ReflectionHit hierarchicalMarch(float3 origin,float3 direction,float2 extent,float dither,uint steps) {
    ReflectionHit none;
    none.pixel=0;
    none.travelled=-1;
    none.lengthPixels=0;
    none.confidence=0;
    const float wMin=1e-3;
    float len=reflection.limits.y;
    float4 c0=reflection.source.apply(float4(origin,1));
    float4 c1=reflection.source.apply(float4(origin+direction*len,1));
    if(!(c0.w>wMin)) return none;
    if(c1.w<wMin) {
        // Stop at the previous eye plane: beyond it the projection folds over.
        len*=(c0.w-wMin)/(c0.w-c1.w);
        c1=reflection.source.apply(float4(origin+direction*len,1));
    }
    float2 p0=(c0.xy/c0.w*float2(.5,-.5)+.5)*extent;
    float2 p1=(c1.xy/c1.w*float2(.5,-.5)+.5)*extent;
    // Homogeneous interpolation: 1/w and depth/w are linear across the image, in both projections.
    float k0=1/c0.w, k1=1/c1.w;
    float3 eye=reflection.eye.xyz, forward=reflection.forward.xyz;
    float z0=dot(origin-eye,forward)*k0, z1=dot(origin+direction*len-eye,forward)*k1;
    float2 delta=p1-p0;
    float sEnd=1;
    [unroll] for(int a=0;a<2;a++) {
        if(delta[a]>0 && p1[a]>extent[a]) sEnd=min(sEnd,(extent[a]-p0[a])/delta[a]);
        if(delta[a]<0 && p1[a]<0) sEnd=min(sEnd,-p0[a]/delta[a]);
    }
    float span=max(abs(delta.x),abs(delta.y));
    float pixels=span*sEnd;
    if(!(pixels>=1) || !(sEnd>0)) return none;
    float s0=min(sEnd,1.5/pixels*sEnd);
#ifdef REFLECT_WATER
    float thickness=reflectReach();
#else
    float thickness=reflection.limits.z;
#endif
    float perPixel=(sEnd-s0)/pixels;
    float enter=s0;
    int level=1;
    int top=int(reflection.march.w);
    float2 signStep=float2(delta.x>0?1:0,delta.y>0?1:0);
    float2 invDelta=1./max(abs(delta),1e-8);
    int2 base=(int2(extent)+1)/2;
    [loop] for(uint i=0;i<steps*2 && enter<sEnd;i++) {
        float2 point=p0+delta*enter;
        int cell=1<<level;
        int2 size=level==0 ? int2(extent) : max(int2(1),base>>(level-1));
        // Pick the cell on the outgoing side of an exact boundary.
        int2 xy=clamp(int2(floor((point+sign(delta)*.0005)/float(cell))),int2(0),size-1);
        float2 end=(float2(xy)+signStep)*float(cell);
        if(xy.x==size.x-1 && delta.x>0) end.x=extent.x;
        if(xy.y==size.y-1 && delta.y>0) end.y=extent.y;
        float2 advance=abs(end-point)*invDelta;
        float exitAt=min(sEnd,enter+min(abs(delta.x)>1e-8?advance.x:1.,abs(delta.y)>1e-8?advance.y:1.));
        float a=reflectRayDepth(z0,z1,k0,k1,enter);
        float b=reflectRayDepth(z0,z1,k0,k1,exitAt);
        float2 range;
        if(level>0) range=depthRange.Load(int3(xy,level-1)).rg;
        else range=reflectHistory.Load(int3(xy,0)).aa;
        if(range.y>0 && max(a,b)>=range.x-range.x/512. && min(a,b)<=range.y+range.y/512.+thickness) {
            if(level>0) {
                level--;
                continue;
            }
            float d=range.x;
            float margin=min(.5*REFLECT_THIN,abs(reflectRayDepth(z0,z1,k0,k1,min(sEnd,exitAt+1.5*perPixel))-b));
            if(max(a,b)>=d-d/512.+margin) {
                // Invert the homogeneous depth at the surface and clamp it to this texel.
                float denominator=z1-z0-d*(k1-k0);
                float hi=abs(denominator)>1e-8 ? clamp((d*k0-z0)/denominator,enter,exitAt) : enter;
                float hiRay=reflectRayDepth(z0,z1,k0,k1,hi);
                float behind=hiRay-d;
                float from=min(.5*REFLECT_THIN,abs(reflectRayDepth(z0,z1,k0,k1,min(sEnd,hi+1.5*perPixel))-hiRay));
#ifdef REFLECT_WATER
                if(REFLECT_WET && behind>from) {
                    // It passed behind something. From here on the ray looks only for what is as deep as that.
                    float bound=reflectDeep(p0+delta*hi,d,extent,thickness);
                    if(behind>bound+d/512.) {
                        thickness=max(bound,reflection.limits.z);
                        enter=max(exitAt,enter+.001/span);
                        continue;
                    }
                    thickness=bound;
                }
                ReflectionHit result;
                result.confidence=1-smoothstep(from,max(from+.000001,thickness),behind);
#else
                ReflectionHit result;
                result.confidence=1-smoothstep(from,thickness,behind);
#endif
                result.pixel=p0+delta*hi;
                float k=k0+(k1-k0)*hi;
                result.travelled=hi*k1/k*len/reflection.limits.y;
                result.lengthPixels=span*hi;
                return result;
            }
        }
        enter=max(exitAt,enter+.001/span);
        level=min(level+1,top);
    }
    return none;
}

#ifdef REFLECT_WATER
// A film of water from the weather. It covers whole streets, so it takes half the steps. See groundCover.
bool reflectFilm(float rough) { return REFLECT_WET && rough>=.12 && rough<.2; }
#endif
// Mirrors detail::reflectionFade and detail::reflectionLevel.
float reflectFade(float2 pixel,float2 extent,float travelled,float rough) {
    float2 uv=pixel/extent;
    float edge=min(min(uv.x,1-uv.x),min(uv.y,1-uv.y));
    return smoothstep(0.,reflection.march.z,edge)*(1-smoothstep(.8,1.,travelled))*
           (1-smoothstep(.75*reflection.limits.w,reflection.limits.w,rough));
}

// One ray's radiance (premultiplied by its confidence) and confidence, strength not included.
// spread is the pyramid radius in pixels per pixel of image distance.
float4 reflectRay(float3 origin,float3 direction,float2 extent,float dither,uint steps,float rough,float spread) {
    // A jittered history has no stable cell boundary. Keep the dithered march there and
    // for wide cones, where descending to a single leaf undersamples the footprint.
    ReflectionHit hit;
    [branch] if(reflection.currentForward.w>0 || rough>=.2)
        hit=reflectionMarch(origin,direction,extent,dither,steps);
    else hit=hierarchicalMarch(origin,direction,extent,dither,steps);
    [branch] if(hit.travelled<0) return 0;
    float fade=reflectFade(hit.pixel,extent,hit.travelled,rough);
    float2 uv=hit.pixel/extent;
    // Level 0 is the full image, level k a texel of 2^k pixels: the pyramid's mip k - 1,
    // premultiplied with coverage.
    float level=clamp(log2(max(1.,spread*hit.lengthPixels)),0.,reflection.march.w);
    float4 full=float4(reflectHistory.SampleLevel(reflectClamp,uv,0).rgb,1);
    // Blend levels explicitly. Two trilinear samplers can assign different
    // weights at the same fractional LOD, most visibly on brushed metal.
    float lod=max(0.,level-1.);
    float4 coarse=lerp(reflectPyramid.SampleLevel(reflectClamp,uv,floor(lod)),
                       reflectPyramid.SampleLevel(reflectClamp,uv,ceil(lod)),frac(lod));
    float4 c=level<1 ? lerp(full,coarse,level) : coarse;
    float w=fade*hit.confidence*saturate(c.a);
    return float4(c.rgb/max(c.a,1e-4)*w,w);
}

// Physical radiance seen along the reflection and its confidence, strength included. Zero
// confidence leaves the environment alone. A mirror traces one ray whose pyramid level follows
// the cone of tangent alpha = rough^2 (Uludag 2014). From roughness 0.2 four rays at half the
// steps spread over that cone around the mirror direction, changing each frame, so the
// reflection also widens beyond the silhouette that the mirror ray hits.
float4 reflectTrace(float3 origin,float3 n,float3 v,float rough,float2 fragment) {
    float strength=reflection.limits.x;
    [branch] if(!(strength>0) || rough>=reflection.limits.w) return 0;
    uint width,height;
    reflectHistory.GetDimensions(width,height);
    float2 extent=float2(width,height);
    float3 direction=reflect(-v,n);
    float alpha=rough*rough;
    float dither=reflectDither(fragment,reflection.forward.w);
    uint steps=uint(reflection.march.x);
    float4 sum=0;
    [branch] if(rough<.2) {
#ifdef REFLECT_WATER
        if(reflectFilm(rough)) steps=max(1u,steps/2u);
#endif
        sum=reflectRay(origin,direction,extent,dither,steps,rough,alpha);
    } else {
        float3 side=unit(cross(direction,abs(direction.y)<.99 ? float3(0,1,0) : float3(1,0,0)));
        float3 up=cross(side,direction);
        // Over the whole lobe, not its rim: radius alpha * sqrt(u) spreads the four rays evenly
        // over the cone's disc, a stratified radius and golden-angle turns, rotated each frame.
        float turn=frac(dither*7.3123);
#ifdef REFLECT_WATER
        // Where water dries, whole streets are half rough. One ray that turns with each frame has the same mean.
        uint rays=REFLECT_WET?1u:4u;
        float share=REFLECT_WET?1.:.25;
#else
        static const uint rays=4;
        static const float share=.25;
#endif
        [loop] for(uint k=0;k<rays;k++) {
            float u=frac((float(k)+.5)*.25+dither);
            float angle=6.2831853*frac(float(k)*.618034+turn);
            float3 d=unit(direction+alpha*sqrt(u)*(cos(angle)*side+sin(angle)*up));
            // A ray below the surface sees nothing: it keeps the environment's share.
            [branch] if(dot(d,n)>.01)
                sum+=share*reflectRay(origin,d,extent,frac(dither+.37*float(k)),max(1u,steps/2),rough,.5*alpha);
        }
    }
    [branch] if(!(sum.a>0)) return 0;
    return float4(max(sum.rgb/sum.a*reflection.eye.w,0.),sum.a*strength);
}
