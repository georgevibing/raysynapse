// The scene attachments are temporary inputs until the first shaded draw.
#include "types.slang"
float3 unit(float3 v) { return v * rsqrt(max(dot(v,v),1e-14)); }
#include "reflections.slang"

#ifdef MULTISAMPLED
[[vk::binding(0,0)]] Texture2DMS<float4> normals : register(t0);
[[vk::binding(1,0)]] Texture2DMS<float4> positions : register(t1);
#else
[[vk::binding(0,0)]] Texture2D<float4> normals : register(t0);
[[vk::binding(1,0)]] Texture2D<float4> positions : register(t1);
#endif
#ifdef MULTISAMPLED
[[vk::binding(8,0)]] Texture2DMS<float4> mirrorImage : register(t5);
#else
[[vk::binding(8,0)]] Texture2D<float4> mirrorImage : register(t5);
#endif
[[vk::binding(9,0)]] Texture2D<float4> mirrorColour : register(t6);
[[vk::binding(10,0)]] Texture2D<float4> mirrorDepth : register(t7);
[[vk::binding(6,0)]] [format("rgba16f")] WTexture2D<float4> result : register(u0);

uint surfaceCode(float value) {
    uint bits=f32tof16(value);
    return ((bits&32767u)-1024u)|((bits&32768u)>>1);
}
float3 surfaceNormal(uint2 code) {
    float2 uv=float2(code&1023u)/511.-1.;
    float3 n=float3(uv,1-abs(uv.x)-abs(uv.y));
    if(n.z<0) n.xy=(1-abs(uv.yx))*float2(uv.x<0?-1:1,uv.y<0?-1:1);
    return unit(n);
}

float4 mirrorPoint(int2 coord) {
    int2 q=clamp(coord,int2(0),int2(reflection.mirror.xy)-1);
#ifdef MULTISAMPLED
    return mirrorImage.Load(q,0);
#else
    return mirrorImage.Load(int3(q,0));
#endif
}

#ifndef MULTISAMPLED
// Each reduction halves the integer coordinates. The last row of an
// odd-sized image does not stretch all the other rows. Interpolate the
// actual cells and levels explicitly so both players use the same weights.
float4 planarLevel(float2 target,uint2 size,uint level) {
    int2 last=int2(max(uint2(1),size>>level))-1;
    float2 cell=target/float(2u<<level)-.5;
    int2 base=int2(floor(cell));
    int2 a=clamp(base,int2(0),last), b=clamp(base+1,int2(0),last);
    float2 f=frac(cell);
    int l=int(level);
    float4 top=lerp(mirrorColour.Load(int3(a,l)),mirrorColour.Load(int3(b.x,a.y,l)),f.x);
    float4 bottom=lerp(mirrorColour.Load(int3(a.x,b.y,l)),mirrorColour.Load(int3(b,l)),f.x);
    return lerp(top,bottom,f.y);
}
#endif

// Reflection fixes every point on the receiver, so screen UV with X
// reversed addresses the virtual camera, even for an oblique plane.
float4 planarHit(float3 origin,float3 n,float rough,float2 fragment,out float covered) {
    covered=0.;
    float3 delta=origin-reflection.center.xyz;
    float2 edge=float2(reflection.tangent.w,reflection.bitangent.w)
               -abs(float2(dot(delta,reflection.tangent.xyz),dot(delta,reflection.bitangent.xyz)));
    float alignment=dot(n,reflection.plane.xyz);
    float depth=dot(origin-reflection.currentEye.xyz,reflection.currentForward.xyz);
    float reach=reflection.limits.y*(reflection.march.x>32.?1.:.75);
    if(abs(dot(delta,reflection.plane.xyz))>.002 || alignment<.99 || depth>reach ||
       rough>=reflection.center.w || any(edge<0.)) return 0.;
    float2 uv=fragment/float2(reflection.viewport.xy);
    float2 target=float2(1.-uv.x,uv.y)*reflection.mirror.xy;
    // At the finite border fade to the ordinary trace. Inside, an empty
    // texel proves that an old screen hit cannot occupy that direction.
    covered=smoothstep(0.,max(.001,depth/reflection.viewport.y),min(edge.x,edge.y))*
            smoothstep(.99,1.,alignment)*(1.-smoothstep(.85*reach,reach,depth));
    float4 hit=mirrorPoint(int2(target));
    float4 light=float4(hit.rgb,hit.a>0.?1.:0.);
    [branch] if(rough>=.2) {
#ifdef MULTISAMPLED
        // At four camera samples avoid a second pair of mip chains. Read
        // the footprint directly at the mirrored sample positions.
        float distance=hit.a;
        float radius=.5*rough*rough*reflection.mirror.y;
        if(distance<=0.) {
            for(int i=0;i<4;i++) {
                float2 off=float2(i&1,i>>1)-.5;
                distance=max(distance,mirrorPoint(int2(target+off*radius)).a);
            }
        }
        radius*=saturate(1.-depth/max(1e-4,distance));
        float4 sum=0;
        [loop] for(int k=0;k<16;k++) {
            float2 off=(float2(k&3,k>>2)-1.5)*.5;
            int2 q=clamp(int2(target+radius*off),int2(0),int2(reflection.mirror.xy)-1);
            float4 t=mirrorImage.Load(q,k&3);
            sum+=float4(t.rgb,t.a>0.?1.:0.);
        }
        light=sum/16.;
#else
        uint w,h,levels;
        mirrorColour.GetDimensions(0,w,h,levels);
        // Extend the footprint past silhouettes using the deepest neighbour.
        // This is a geometric cone in the virtual view. Its width goes to
        // zero where the object at the reflected depth touches the plane.
        float diameter=reflection.mirror.y*rough*rough;
        float distance=hit.a;
        [branch] if(distance<=0.) {
            // A filtered depth against an empty texel invents a closer
            // object. Read the bounds themselves, ignoring the zero side.
            uint level=min(levels-1,uint(log2(max(1.,diameter))));
            uint2 dims=max(uint2(1),uint2(w,h)>>level);
            int2 cell=int2(floor(target/float(2u<<level)-.5));
            [unroll] for(int k=0;k<4;k++) {
                int2 p=clamp(cell+int2(k&1,k>>1),int2(0),int2(dims)-1);
                distance=max(distance,mirrorDepth.Load(int3(p,int(level))).g);
            }
        }
        diameter*=saturate(1.-depth/max(1e-4,distance));
        float lod=log2(max(1.,diameter));
        float level=clamp(lod-1.,0.,float(levels-1));
        uint lo=uint(level), hi=min(lo+1,levels-1);
        float4 filtered=lerp(planarLevel(target,uint2(w,h),lo),planarLevel(target,uint2(w,h),hi),frac(level));
        light=lerp(light,filtered,saturate(lod));
#endif
    }
    return float4(light.rgb*reflection.mirror.z/max(1e-5,light.a),light.a);
}

[shader("compute")]
[numthreads(8,8,1)]
void reflectTraceCS(uint3 id:SV_DispatchThreadID) {
    if(any(id.xy>=reflection.viewport.xy)) return;
    int2 p=int2(id.xy);
    int2 front=p;
#ifdef WEB
    // A shared render pass puts the front surface below the mirrored view.
    // Separate attachments have exactly the output height, even at reduced scale.
    uint imageWidth,imageHeight;
#ifdef MULTISAMPLED
    uint sampleCount;
    normals.GetDimensions(imageWidth,imageHeight,sampleCount);
#else
    normals.GetDimensions(imageWidth,imageHeight);
#endif
    front.y+=int(imageHeight-reflection.viewport.w);
#endif
#ifdef MULTISAMPLED
    float4 surface=normals.Load(front,0), location=positions.Load(front,0);
#else
    float4 surface=normals.Load(int3(front,0)), location=positions.Load(int3(front,0));
#endif
    float4 reflected=0;
    uint2 code=uint2(surfaceCode(surface.w),surfaceCode(location.w));
    float rough=float(((code.x>>10)&30u)|((code.y>>10)<<5))/1000.;
    [branch] if(surface.w!=0 && rough<reflection.limits.w) {
        float3 n=surfaceNormal(code);
        float3 origin=surface.xyz+location.xyz;
        float3 v=reflection.currentEye.w>0 ? -unit(reflection.currentForward.xyz) : unit(reflection.currentEye.xyz-origin);
        float2 fragment=float2(p)+.5;
        float4 planar=0;
        float covered=0;
        [branch] if(reflection.mirror.w>0.) planar=planarHit(origin,n,rough,fragment,covered);
        [branch] if(covered<1.) reflected=reflectTrace(origin,n,v,rough,fragment);
        [branch] if(covered>0.) {
            float weight=covered*planar.a*reflection.mirror.w;
            float tail=(1.-covered)*reflected.a;
            reflected=float4((planar.rgb*weight+reflected.rgb*tail)/max(1e-8,weight+tail),weight+tail);
        }
    }
    if((code.x&1024u)!=0) reflected.a=-reflected.a;
    result.Store(id.xy,min(reflected,65000.));
}
