// What a view's compute passes know about its depth, and the search for the horizon around a place
// (ground-truth ambient occlusion, Jimenez et al. 2016). ambient-occlusion.slang runs it at every
// pixel and light-points.slang at a few points. ambient-occlusion.hpp holds the CPU twin.
static const float OCCLUSION_PI=3.14159265358979;
static const float OCCLUSION_FALLOFF=.2; // ambient-occlusion.hpp, occlusionFalloff

struct OcclusionFrame {
    float4x4 unproject; // (ndc x, ndc y, depth, 1) to the position relative to the eye, homogeneous.
    float4 forward;     // w: 1 for an orthographic view.
    float4 right;       // w: radius in metres.
    float4 up;          // w: pixels per metre at unit depth, or per metre if parallel.
    float4 size;        // Width, height and their reciprocals.
    float4 temporal;    // Jitter change in UV (xy), history usable (z), accumulate (w).
    float4 control;     // Slices, steps, noise frame, farthest sample in pixels.
    float4 depth;       // Key of a depth value: x * depth + y. Clear depth (z).
    float4 eye;         // The eye in the world.
#ifdef LIGHT_POINTS
    uint4 layout;       // First word of the points, blocks across and down, first word of the body shade or 0.
#endif
};
[[vk::binding(0,0)]] ConstantBuffer<OcclusionFrame> occlusion : register(b0);
#ifdef FOUR_SAMPLES
[[vk::binding(1,0)]] Texture2DMS<float> depthImage : register(t0);
#ifdef LIGHT_POINTS
// The first sample that a surface covers, so a block that a surface only touches has a point too.
float depthAt(int2 p) {
    float z=depthImage.Load(p,0);
    [loop] for(int i=1;i<4 && z==occlusion.depth.z;++i) z=depthImage.Load(p,i);
    return z;
}
#else
// Sample 0 of each pixel. The camera pass resolves nothing for this pass.
float depthAt(int2 p) { return depthImage.Load(p,0); }
#endif
#else
[[vk::binding(1,0)]] Texture2D<float> depthImage : register(t0);
[[vk::binding(7,0)]] SamplerState depthNearest : register(s0);
float depthAt(int2 p) { return depthImage.Load(int3(p,0)); }
#endif

int2 extent() { return int2(occlusion.size.xy); }
bool parallelView() { return occlusion.forward.w>0.; }
bool isSky(float z) { return z==occlusion.depth.z; }
// The inverse axial depth, or the axial depth if parallel. Affine in the depth value.
float depthKey(float z) { return z*occlusion.depth.x+occlusion.depth.y; }
float axialOf(float z) { float k=depthKey(z); return parallelView()?k:1./k; }
float3 positionAt(float2 pixel,float z) {
    float2 ndc=pixel*occlusion.size.zw*float2(2,-2)+float2(-1,1);
    float4 h=mul(occlusion.unproject,float4(ndc,z,1));
    return h.xyz/h.w;
}
// The depth of four pixels: p, the one to its right, the one below and the one across. Outside the
// view each stands for the nearest pixel inside, also where the image is larger than the view.
float4 depthQuad(int2 p) {
    int2 last=extent()-1;
#ifdef FOUR_SAMPLES
    int2 a=clamp(p,int2(0,0),last), b=clamp(p+1,int2(0,0),last);
    return float4(depthAt(a),depthAt(int2(b.x,a.y)),depthAt(int2(a.x,b.y)),depthAt(b));
#else
    uint width,height;
    depthImage.GetDimensions(width,height);
    // One gather in place of four loads. Its order is bottom left, bottom right, top right, top left.
    float2 corner=float2(clamp(p,int2(0,0),max(last-1,int2(0,0))))+1.;
    float4 z=depthImage.Gather(depthNearest,corner/float2(width,height)).wzxy;
    if(p.x<0) z.yw=z.xz;
    else if(p.x>=last.x) z.xz=z.yw;
    if(p.y<0) z.zw=z.xy;
    else if(p.y>=last.y) z.xy=z.zw;
    return z;
#endif
}

// Depth at continuous pixel coordinates: bilinear where the four pixels around lie on one
// plane, else the nearest pixel, and the sky where one of the four is the sky.
// ambient-occlusion.hpp, coplanar and OcclusionImage::surface.
float surfaceDepth(float2 pixel) {
    float2 t=pixel-.5, base=floor(t), f=t-base;
    float4 z=depthQuad(int2(base));
    if(any(z==occlusion.depth.z)) return occlusion.depth.z;
    float4 k=z*occlusion.depth.x+occlusion.depth.y; // depthKey
    float lo=min(min(k.x,k.y),min(k.z,k.w)), hi=max(max(k.x,k.y),max(k.z,k.w));
    float residual=abs(k.x+k.w-k.y-k.z);
    bool plane=lo>0. && hi<=1.5*lo && residual<=.01*(abs(k.x-k.w)+abs(k.y-k.z))+1e-4*lo;
    if(plane) return lerp(lerp(z.x,z.y,f.x),lerp(z.z,z.w,f.x),f.y);
    int2 near=int2(floor(pixel))-int2(base); // The pixel itself, one of the four.
    float2 row=near.y>0?z.zw:z.xy;
    return near.x>0?row.y:row.x;
}

bool pointAt(int2 p,out float3 position) {
    position=0;
    if(any(p<0) || any(p>=extent())) return false;
    float z=depthAt(p);
    if(isSky(z)) return false;
    position=positionAt(float2(p)+.5,z);
    return true;
}
// On each axis, the side whose straight-line prediction of the centre depth is better.
float3 tangent(int2 p,float3 c,int2 d,float3 fallback) {
    float3 n1,n2,p1,p2;
    bool hn1=pointAt(p-d,n1), hn2=pointAt(p-2*d,n2), hp1=pointAt(p+d,p1), hp2=pointAt(p+2*d,p2);
    float3 f=occlusion.forward.xyz;
    float dc=dot(c,f);
    float before=hn1&&hn2 ? abs(2.*dot(n1,f)-dot(n2,f)-dc) : 1e30;
    float after=hp1&&hp2 ? abs(2.*dot(p1,f)-dot(p2,f)-dc) : 1e30;
    if(before<after) return c-n1;
    if(hp1) return p1-c;
    return hn1 ? c-n1 : fallback;
}
// ambient-occlusion.hpp, occlusionNoise.
float2 noiseAt(int2 p) {
    static const uint bayer[16]={0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
    uint index=bayer[(uint(p.y)&3u)*4u+(uint(p.x)&3u)];
    float2 r=float2((float(index)+.5)/16.,frac(float(index)*.6180339887+.5));
    if(occlusion.temporal.w>0.) r=frac(r+occlusion.control.z*float2(.7548776662,.5698402910));
    return r;
}

// The open share of the half circle above a surface at p, seen from the pixel position centre.
float horizonOpen(float2 centre,float3 p,float3 n,float3 v,float2 noise) {
    float3 f=occlusion.forward.xyz;
    float depth=dot(p,f), radius=occlusion.right.w;
    float pixels=min(occlusion.control.w,radius*(parallelView()?occlusion.up.w:occlusion.up.w/depth));
    float total=0., open=0.; // Occluded and open integrals over the same slices.
    [branch] if(pixels>=1.) {
        float3 e1=normalize(occlusion.right.xyz-dot(occlusion.right.xyz,v)*v), e2=cross(v,e1);
        uint slices=uint(occlusion.control.x), steps=uint(occlusion.control.y);
        for(uint slice=0u;slice<slices;++slice) {
            float phi=(float(slice)+noise.x)/float(slices)*OCCLUSION_PI;
            float3 ortho=cos(phi)*e1+sin(phi)*e2;
            // The screen direction of the slice at this pixel, y down.
            float along=dot(ortho,f);
            float2 omega=parallelView()
                ? float2(dot(ortho,occlusion.right.xyz),-dot(ortho,occlusion.up.xyz))
                : float2(depth*dot(ortho,occlusion.right.xyz)-dot(p,occlusion.right.xyz)*along,
                         -(depth*dot(ortho,occlusion.up.xyz)-dot(p,occlusion.up.xyz)*along));
            omega=normalize(omega);
            float3 axis=normalize(cross(ortho,v));
            float3 projected=n-axis*dot(n,axis);
            float len=length(projected);
            if(len<1e-6) continue;
            float cosN=clamp(dot(projected,v)/len,-1.,1.);
            float angle=(dot(ortho,projected)<0.?-1.:1.)*acos(cosN);
            float low[2]={cos(angle+OCCLUSION_PI/2.),cos(angle-OCCLUSION_PI/2.)};
            float horizon[2]={low[0],low[1]};
            float start=frac(noise.y+float(slice)*.6180339887);
            for(uint step=0u;step<steps;++step) {
                float s=(float(step)+start)/float(steps)+1.3/pixels;
                float2 offset=omega*(s*pixels);
                [unroll] for(int side=0;side<2;++side) {
                    float2 at=centre+(side==0?offset:-offset);
                    if(any(at<0.) || any(at>=occlusion.size.xy)) continue;
                    float zq=surfaceDepth(at);
                    if(isSky(zq)) continue;
                    float3 delta=positionAt(at,zq)-p;
                    float distance=length(delta);
                    if(!(distance>1e-6)) continue;
                    float weight=saturate(((1.+OCCLUSION_FALLOFF/2.)*radius-distance)/(OCCLUSION_FALLOFF*radius));
                    horizon[side]=max(horizon[side],lerp(low[side],dot(delta/distance,v),weight));
                }
            }
            float h0=-acos(clamp(horizon[1],-1.,1.)), h1=acos(clamp(horizon[0],-1.,1.));
            h0=angle+clamp(h0-angle,-OCCLUSION_PI/2.,OCCLUSION_PI/2.);
            h1=angle+clamp(h1-angle,-OCCLUSION_PI/2.,OCCLUSION_PI/2.);
            float sinN=sin(angle);
            float arc0=(cosN+2.*h0*sinN-cos(2.*h0-angle))/4., arc1=(cosN+2.*h1*sinN-cos(2.*h1-angle))/4.;
            total+=len*(arc0+arc1);
            open+=len*(cosN+angle*sinN);
        }
    }
    return open>0. ? clamp(total/open,0.,2.) : 1.;
}
