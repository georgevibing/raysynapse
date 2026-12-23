// Ambient occlusion of gpu::Pipeline, two compute passes after the camera pass.
// HORIZON: ground-truth ambient occlusion (Jimenez et al. 2016) from the depth the
// camera pass wrote, one value and a normal per pixel. FILTER: a depth- and
// normal-aware 5 x 5 filter that cancels the 4 x 4 noise pattern, then temporal
// accumulation along the motion target. The next frame's camera pass reads the
// result (transport.slang, occlusionScale). ambient-occlusion.hpp holds the CPU
// twin of this kernel that the portable tests check. See docs/ambient-occlusion.md.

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
};
[[vk::binding(0,0)]] ConstantBuffer<OcclusionFrame> occlusion : register(b0);
#ifdef FOUR_SAMPLES
// Sample 0 of each pixel. The camera pass resolves nothing for this pass.
[[vk::binding(1,0)]] Texture2DMS<float> depthImage : register(t0);
[[vk::binding(2,0)]] Texture2DMS<float4> motionImage : register(t1);
float depthAt(int2 p) { return depthImage.Load(p,0); }
float4 motionAt(int2 p) { return motionImage.Load(p,0); }
#else
[[vk::binding(1,0)]] Texture2D<float> depthImage : register(t0);
[[vk::binding(2,0)]] Texture2D<float4> motionImage : register(t1);
[[vk::binding(7,0)]] SamplerState depthNearest : register(s0);
float depthAt(int2 p) { return depthImage.Load(int3(p,0)); }
float4 motionAt(int2 p) { return motionImage.Load(int3(p,0)); }
#endif
// HORIZON writes, FILTER reads: visibility as half in the low 16 bits, octahedral normal above.
[[vk::binding(3,0)]] RWStructuredBuffer<uint> raw : register(u0);
// The view's field from the last frame, and this frame's. ambient-occlusion.hpp, packField.
[[vk::binding(4,0)]] StructuredBuffer<uint> history : register(t2);
[[vk::binding(5,0)]] RWStructuredBuffer<uint> field : register(u1);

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

#ifdef HORIZON
#ifdef RELIGHT
static const float CLEAR_FIELD=.25;
#else
static const float CLEAR_FIELD=1.;
#endif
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
uint encodeNormal(float3 n) {
    float2 o=n.xy/(abs(n.x)+abs(n.y)+abs(n.z));
    if(n.z<0.) o=(1.-abs(o.yx))*float2(o.x>=0.?1.:-1.,o.y>=0.?1.:-1.);
    uint2 q=uint2(round(saturate(o*.5+.5)*255.));
    return q.x|(q.y<<8u);
}
// ambient-occlusion.hpp, occlusionNoise.
float2 noiseAt(int2 p) {
    static const uint bayer[16]={0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
    uint index=bayer[(uint(p.y)&3u)*4u+(uint(p.x)&3u)];
    float2 r=float2((float(index)+.5)/16.,frac(float(index)*.6180339887+.5));
    if(occlusion.temporal.w>0.) r=frac(r+occlusion.control.z*float2(.7548776662,.5698402910));
    return r;
}

#ifdef RELIGHT
// OcclusionQuality::traced. How the light at a pixel compares with what the probes around it say
// (diffuse-grid.slang). One ray looks for a surface nearby and one goes to each emitter, so a small
// thing gets its soft shadow and its contact. A quarter of the ratio, 0 to 2.5, takes the place of
// visibility.
[[vk::binding(6,0)]] StructuredBuffer<uint> lightSet : register(t3);
#define FIELD_ONLY 1
#include "diffuse-grid.slang"
#include "diffuse-rays.slang"
float bright(float3 c) { return dot(c,float3(.2126,.7152,.0722)); }
// What the emitters send to p, one ray to each. Skip those that hardly count beside the rest.
float lampLight(uint base,float3 p,float3 n,float2 noise,float faint) {
    uint emitters=lightSet[base+3u];
    float sum=0.;
    [loop] for(uint j=0u;j<emitters;++j) {
        uint emitter=lightSet[base+12u+j];
        float2 xi=frac(noise+float(j)*float2(.7548776662,.5698402910));
        float3 d;
        float distance,solid;
        float light=bright(emitterPoint(base,emitter,p,xi,d,distance,solid));
        light*=max(0.,dot(n,d))*solid/(OCCLUSION_PI+solid);
        if(light<=faint) continue;
        uint hit=firstSurface(base,miss,p,d,distance);
        if(hit==miss || hit==emitter) sum+=light;
    }
    return sum;
}
// Triangles are flat, but the camera shades them round. Average the normals that belong to one
// curved surface around the pixel, a few random ones per frame. A real edge keeps its own.
float3 roundNormal(int2 px,float3 p,float3 n,float2 noise) {
    float reach=.02*occlusion.size.y;
    float3 sum=n;
    [unroll] for(int i=0;i<4;++i) {
        float turn=2.*OCCLUSION_PI*(noise.x+.25*float(i)),far=reach*sqrt(frac(noise.y+.25*float(i)));
        int2 q=px+int2(round(far*float2(cos(turn),sin(turn))));
        if(any(q<0) || any(q>=extent())) continue;
        float z=depthAt(q);
        if(isSky(z)) continue;
        float3 at=positionAt(float2(q)+.5,z),to=at-p;
        float3 m=normalize(cross(tangent(q,at,int2(1,0),occlusion.right.xyz),tangent(q,at,int2(0,1),-occlusion.up.xyz)));
        if(dot(m,at)>0.) m=-m;
        // On a curve the way between two points lies halfway between their planes.
        float gap=abs(dot(to,normalize(n+m)));
        if(dot(m,n)>.85 && gap<=.08*length(to)+.0005*length(p)) sum+=m;
    }
    return normalize(sum);
}
// P lies on the surface, where the camera asks the probes. From starts the rays.
float relight(float3 p,float3 from,float3 n,float3 v,float2 noise) {
    uint base=uint(occlusion.depth.w),info=lightSet[base+23u];
    float4 sun=gridVector(info+20u),power=gridVector(info+24u); // Ambient, environment and bounce strength.
    FieldLight field=fieldLight(base,p,n,v);
    float sky=power.x+power.y*max(0.,bright(gridRGB(info+4u)+gridRGB(info+8u)*n.x+gridRGB(info+12u)*n.y+gridRGB(info+16u)*n.z));
    float whole=power.z*bright(field.bounce)+field.sky*sky;
    if(!(whole>1.e-7)) return 1.;
    float rest=power.z*field.rest+field.sky*sky;
    float lamps=power.z*lampLight(base,from,n,noise,.002*whole/max(power.z,1.e-6));
    // A nearby surface replaces the light that the probes saw from its direction.
    float2 r=frac(noise.yx+float2(.37,.71));
    float3 side=normalize(abs(n.y)<.9?cross(n,float3(0,1,0)):cross(n,float3(1,0,0)));
    float spread=sqrt(r.x),turn=2.*OCCLUSION_PI*r.y;
    float3 d=side*(spread*cos(turn))+cross(n,side)*(spread*sin(turn))+n*sqrt(1.-r.x);
    float reach=1.5*fieldSpacing(base,0u),distance=reach;
    float3 facing;
    bool back;
    uint id=fieldTrace(base,from,d,distance,facing,back);
    float close=distance/reach;
    if(id<miss-1u && back) rest*=smoothstep(.6,1.,close); // Pressed into a solid.
    else if(id<miss-1u) {
        float3 at=from+d*distance+facing*.003;
        // Look from beside the hit, never from behind the surface that the ray left.
        FieldLight seen=fieldLight(base,at,facing,-d*saturate(3.*distance/fieldSpacing(base,0u)));
        float light=power.z*(seen.rest+lampLight(base,at,facing,frac(noise+.5),.01*whole/max(power.z,1.e-6)))+seen.sky*sky;
        float limit=1.e5,direct=power.z*sun.w*dot(facing,sun.xyz)/OCCLUSION_PI;
        if(direct>.01*whole && firstSurface(base,miss,at,sun.xyz,limit)==miss) light+=direct;
        rest=lerp(light*bright(gridRGB(gridShape(base,id)+16u)),rest,close*close);
    }
    // One bright ray must not flash where few neighbours can outvote it.
    return clamp((rest+lamps)/whole,0.,2.5);
}
#endif

[shader("compute")][numthreads(8,8,1)]
void horizonPass(uint3 id:SV_DispatchThreadID) {
    int2 px=int2(id.xy);
    if(any(px>=extent())) return;
    uint index=uint(px.y)*uint(occlusion.size.x)+uint(px.x);
    float z=depthAt(px);
    if(isSky(z)) {
        raw[index]=f32tof16(CLEAR_FIELD);
        return;
    }
    float3 p=positionAt(float2(px)+.5,z);
    float3 f=occlusion.forward.xyz;
    float3 v=parallelView() ? -f : normalize(-p);
    float3 n=normalize(cross(tangent(px,p,int2(1,0),occlusion.right.xyz),tangent(px,p,int2(0,1),-occlusion.up.xyz)));
    if(dot(n,v)<0.) n=-n;
    float depth=dot(p,f), radius=occlusion.right.w;
#ifdef RELIGHT
    float2 noise=noiseAt(px);
    float3 at=p+occlusion.eye.xyz,round=parallelView()?n:roundNormal(px,p,n,frac(noise.yx+.5));
    raw[index]=f32tof16(.25*relight(at,at+n*(.004+.0015*depth),round,v,noise))|(encodeNormal(n)<<16u);
#else
    float pixels=min(occlusion.control.w,radius*(parallelView()?occlusion.up.w:occlusion.up.w/depth));
    float total=0., open=0.; // Occluded and open integrals over the same slices.
    [branch] if(pixels>=1.) {
        float2 noise=noiseAt(px);
        float3 e1=normalize(occlusion.right.xyz-dot(occlusion.right.xyz,v)*v), e2=cross(v,e1);
        uint slices=uint(occlusion.control.x), steps=uint(occlusion.control.y);
        float2 centre=float2(px)+.5;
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
    float visibility=open>0. ? clamp(total/open,0.,2.) : 1.;
    raw[index]=f32tof16(visibility)|(encodeNormal(n)<<16u);
#endif
}
#endif

#ifdef FILTER
float3 decodeNormal(uint bits) {
    float2 o=float2(float(bits&255u),float((bits>>8u)&255u))/255.*2.-1.;
    float3 n=float3(o,1.-abs(o.x)-abs(o.y));
    if(n.z<0.) n.xy=(1.-abs(n.yx))*float2(n.x>=0.?1.:-1.,n.y>=0.?1.:-1.);
    return normalize(n);
}
// The inverse of a general 4 x 4 matrix, by cofactors.
float4x4 inverseOf(float4x4 m) {
    float4x4 r;
    [unroll] for(int i=0;i<4;++i)
        [unroll] for(int j=0;j<4;++j) {
            float3x3 minor;
            [unroll] for(int a=0,ra=0;a<4;++a) {
                if(a==j) continue;
                [unroll] for(int b=0,cb=0;b<4;++b) {
                    if(b==i) continue;
                    minor[ra][cb]=m[a][b];
                    ++cb;
                }
                ++ra;
            }
            r[i][j]=(((i+j)&1)!=0?-1.:1.)*determinant(minor);
        }
    float det=dot(float4(m[0][0],m[0][1],m[0][2],m[0][3]),float4(r[0][0],r[1][0],r[2][0],r[3][0]));
    return r/det;
}
// The header after the field: see ambient-occlusion.hpp, occlusionHeader.
void writeHeader(uint at) {
    float4x4 project=inverseOf(occlusion.unproject);
    [unroll] for(int r=0;r<4;++r)
        [unroll] for(int c=0;c<4;++c)
            field[at+uint(r*4+c)]=asuint(project[r][c]);
    [unroll] for(int k=0;k<3;++k) {
        field[at+16u+uint(k)]=asuint(occlusion.eye[k]);
        field[at+19u+uint(k)]=asuint(occlusion.forward[k]);
    }
}
uint packField(float visibility,uint frames,float depth) {
    uint v=uint(round(saturate(visibility)*4095.));
    return (v<<4u)|min(frames,15u)|(f32tof16(min(depth,65504.))<<16u);
}

// Rays: how many frames a stored count of 0 to 15 stands for. 1 to 8, then half as many again each time.
float raysKept(uint count) { return count<8u?float(count+1u):8.*exp2(.5*float(count-7u)); }

[shader("compute")][numthreads(8,8,1)]
void filterPass(uint3 id:SV_DispatchThreadID) {
    int2 px=int2(id.xy);
    int2 size=extent();
    if(any(px>=size)) return;
    if(all(px==0)) writeHeader(uint(size.x)*uint(size.y));
    uint index=uint(px.y)*uint(size.x)+uint(px.x);
    float z=depthAt(px);
    if(isSky(z)) {
        field[index]=packField(1.,0u,0.);
        return;
    }
    float3 p=positionAt(float2(px)+.5,z);
    float3 n=decodeNormal(raw[index]>>16u);
    float radius=occlusion.right.w;
    // Weights 1 2 2 2 1 on each axis give every cell of the 4 x 4 noise pattern the same total.
    static const float taps[5]={1.,2.,2.,2.,1.};
    float sum=0., squares=0., weights=0., weights2=0.;
    for(int dy=-2;dy<=2;++dy)
        for(int dx=-2;dx<=2;++dx) {
            int2 q=px+int2(dx,dy);
            if(any(q<0) || any(q>=size)) continue;
            float zq=depthAt(q);
            if(isSky(zq)) continue;
            uint bits=raw[uint(q.y)*uint(size.x)+uint(q.x)];
            float3 pq=positionAt(float2(q)+.5,zq);
            float w=taps[dx+2]*taps[dy+2];
            w*=saturate(1.-abs(dot(pq-p,n))/(.1*radius));
            float facing=saturate(dot(n,decodeNormal(bits>>16u)));
            facing*=facing;
            facing*=facing;
            w*=facing*facing;
            float v=f16tof32(bits&0xffffu);
            sum+=w*v;
            squares+=w*v*v;
            weights+=w;
            weights2+=w*w;
        }
    float mean=weights>0. ? sum/weights : 1.;
    // The uncertainty of the weighted mean, not the spread of single pixels: the history may
    // differ from this frame only by what the mean itself cannot tell apart.
    float spread=weights>0. ? sqrt(max(0.,squares/weights-mean*mean)*weights2)/weights : 0.;
    bool rays=occlusion.depth.w>0.;
    float visibility=min(1.,mean);
    uint frames=0u;
    float depth=dot(p,occlusion.forward.xyz);
    [branch] if(occlusion.temporal.z>0.) {
        float4 motion=motionAt(px);
        if(motion.z>0.) {
            // The last frame's field lies on its own jittered pixel grid.
            float2 uv=(float2(px)+.5)*occlusion.size.zw+motion.xy-occlusion.temporal.xy;
            float2 t=uv*occlusion.size.xy-.5, base=floor(t), f=t-base;
            float3 v=parallelView() ? -occlusion.forward.xyz : normalize(-p);
            float footprint=parallelView() ? 1./occlusion.up.w : depth/occlusion.up.w;
            float tolerance=.02*motion.z+2.*footprint/max(abs(dot(n,v)),.2);
            float kept=0., value=0.;
            uint fewest=15u;
            [unroll] for(int i=0;i<4;++i) {
                int2 q=int2(base)+int2(i&1,i>>1);
                if(any(q<0) || any(q>=size)) continue;
                uint packed=history[uint(q.y)*uint(size.x)+uint(q.x)];
                float w=((i&1)!=0?f.x:1.-f.x)*((i>>1)!=0?f.y:1.-f.y);
                if(!(abs(f16tof32(packed>>16u)-motion.z)<=tolerance) || w<=0.) continue;
                kept+=w;
                value+=w*float((packed>>4u)&4095u)/4095.;
                if(!rays || w>.05) fewest=min(fewest,packed&15u);
            }
            if(kept>.01) {
                // Clip the history to this frame's neighbourhood, so a change in the
                // scene replaces it within a few frames instead of trailing.
                float margin=max(1.5*spread,.01);
                [branch] if(rays) {
                    // One ray that agrees with itself proves nothing, and noise grows with the light it carries.
                    float others=max(weights*weights/max(weights2,1.e-9)-1.,.02),scale=4.*max(max(mean,value/kept),.25);
                    margin=3.*sqrt((max(0.,squares/max(weights,1.e-9)-mean*mean)+scale*scale*(.004+.06/others))/others);
                }
                float last=clamp(value/kept,visibility-margin,visibility+margin);
                [branch] if(rays) {
                    // Remember longer while nothing changes, and little after a change or in motion.
                    if(abs(last-value/kept)>.002) fewest=min(fewest,4u);
                    float more=raysKept(fewest+1u)-raysKept(fewest);
                    bool later=more<=1. || uint(occlusion.control.z)%uint(ceil(more))==0u;
                    frames=min(fewest+(later?1u:0u),min(uint(occlusion.control.y),dot(motion.xy,motion.xy)>1.e-8?9u:15u));
                    visibility=lerp(last,visibility,1./raysKept(frames));
                } else {
                    frames=min(fewest+1u,15u);
                    visibility=lerp(last,visibility,1./float(frames+1u));
                }
            }
        }
    }
    field[index]=packField(visibility,frames,depth);
}
#endif
