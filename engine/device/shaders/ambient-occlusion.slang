// Ambient occlusion of gpu::Pipeline, two compute passes after the camera pass.
// HORIZON: ground-truth ambient occlusion (Jimenez et al. 2016) from the depth the
// camera pass wrote, one value and a normal per pixel. FILTER: a depth- and
// normal-aware 5 x 5 filter that cancels the 4 x 4 noise pattern, then temporal
// accumulation along the motion target. The next frame's camera pass reads the
// result (transport.slang, occlusionScale). ambient-occlusion.hpp holds the CPU
// twin of this kernel that the portable tests check. See docs/ambient-occlusion.md.
// AT_POINTS: rays start at the light points of the view (points.slang) and not at every pixel. SMOOTH
// evens them out between points and FILTER reads the points around a pixel, then its history.

#include "horizon.slang"
#ifdef AT_POINTS
#ifdef FILTER
#define POINT_READ 1
#else
#define POINT_PLACE 1
#endif
[[vk::binding(6,0)]] StructuredBuffer<uint> lightSet : register(t3); // The points lie in it.
#endif
#include "points.slang"
#ifdef FOUR_SAMPLES
[[vk::binding(2,0)]] Texture2DMS<float4> motionImage : register(t1);
float4 motionAt(int2 p) { return motionImage.Load(p,0); }
#else
[[vk::binding(2,0)]] Texture2D<float4> motionImage : register(t1);
float4 motionAt(int2 p) { return motionImage.Load(int3(p,0)); }
#endif
// HORIZON writes, FILTER reads: visibility as half in the low 16 bits, octahedral normal above. With
// AT_POINTS first a word for each point, then two from SMOOTH: mean and variance as halves, and how many
// other rays stand behind them. ambient-occlusion.hpp, occlusionRaw.
[[vk::binding(3,0)]] RWStructuredBuffer<uint> raw : register(u0);
// The view's field from the last frame, and this frame's. ambient-occlusion.hpp, packField.
[[vk::binding(4,0)]] StructuredBuffer<uint> history : register(t2);
[[vk::binding(5,0)]] RWStructuredBuffer<uint> field : register(u1);
#ifdef AT_POINTS
int2 pointBlocks() { return (extent()+3)/4; }
uint pointCount() { int2 b=pointBlocks(); return 2u*uint(b.x*b.y); }
uint pointIndex(int3 id) { int2 b=pointBlocks(); return uint((id.z*b.y+id.y)*b.x+id.x); }
uint pointStart() { return uint(occlusion.eye.w); }
#ifdef POINT_PLACE
bool placeAt(int3 id,out Place place) {
    uint at=pointStart()+pointStride*pointIndex(id);
    return placeFrom(uint2(lightSet[at],lightSet[at+1u]),id.xy,place);
}
#endif
#endif

#if defined(RELIGHT) || defined(AT_POINTS)
static const float CLEAR_FIELD=.25;
#else
static const float CLEAR_FIELD=1.;
#endif
#ifdef HORIZON
#ifdef RELIGHT
// OcclusionQuality::traced. How the light at a pixel compares with what the probes around it say
// (diffuse-grid.slang). One ray looks for a surface nearby and one goes to each emitter, so a small
// thing gets its soft shadow and its contact. A quarter of the ratio, 0 to 2.5, takes the place of
// visibility.
#ifndef AT_POINTS
[[vk::binding(6,0)]] StructuredBuffer<uint> lightSet : register(t3);
#endif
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
    FieldLight field=fieldLight(base,p,n,v,1.e9);
    float sky=power.x+power.y*max(0.,bright(gridRGB(info+4u)+gridRGB(info+8u)*n.x+gridRGB(info+12u)*n.y+gridRGB(info+16u)*n.z));
    float whole=power.z*bright(field.bounce)+field.sky*sky;
    if(!(whole>1.e-7)) return 1.;
    float rest=power.z*field.rest+field.sky*sky;
    float lamps=power.z*lampLight(base,from,n,noise,.002*whole/max(power.z,1.e-6));
    // A nearby surface sends its own light in place of what the probes saw from its direction. The rest
    // of their light stays: it knows the ground and the walls already.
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
        FieldLight seen=fieldLight(base,at,facing,-d,.9*distance);
        float light=power.z*(seen.rest+lampLight(base,at,facing,frac(noise+.5),.01*whole/max(power.z,1.e-6)))+seen.sky*sky;
        float limit=1.e5,direct=power.z*sun.w*dot(facing,sun.xyz)/OCCLUSION_PI;
        if(direct>.01*whole && firstSurface(base,miss,at,sun.xyz,limit)==miss) light+=direct;
        float3 around=gridRGB(info+8u)*d.x+gridRGB(info+12u)*d.y+gridRGB(info+16u)*d.z;
        float beyond=power.x+power.y*max(0.,bright(gridRGB(info+4u)+1.5*around));
        float known=power.z*fieldToward(field.far,d)+min(1.,fieldToward(field.open,d))*beyond;
        rest=max(0.,rest+(light*bright(gridRGB(gridShape(base,id)+16u))-known)*(1.-close*close));
    }
    // One bright ray must not flash where few neighbours can outvote it.
    return clamp((rest+lamps)/whole,0.,2.5);
}
#endif

[shader("compute")][numthreads(8,8,1)]
void horizonPass(uint3 id:SV_DispatchThreadID) {
#ifdef AT_POINTS
    int3 point=int3(id);
    Place place;
    if(any(point.xy>=pointBlocks()) || !placeAt(point,place)) return;
    // The second point of a block looks in other directions than the first.
    float2 noise=noiseAt(point.xy+int2(point.z,2*point.z));
    float3 at=place.p+occlusion.eye.xyz,n=place.n,round=parallelView()?n:roundNormal(place.pixel,place.p,n,frac(noise.yx+.5));
    float depth=dot(place.p,occlusion.forward.xyz);
    raw[pointIndex(point)]=f32tof16(.25*relight(at,at+n*(.004+.0015*depth),round,toEye(place.p),noise));
#else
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
#ifdef RELIGHT
    float depth=dot(p,f);
    float2 noise=noiseAt(px);
    float3 at=p+occlusion.eye.xyz,round=parallelView()?n:roundNormal(px,p,n,frac(noise.yx+.5));
    raw[index]=f32tof16(.25*relight(at,at+n*(.004+.0015*depth),round,v,noise))|(encodeNormal(n)<<16u);
#else
    float visibility=horizonOpen(float2(px)+.5,p,n,v,noiseAt(px));
    raw[index]=f32tof16(visibility)|(encodeNormal(n)<<16u);
#endif
#endif
}
#endif

#ifdef SMOOTH
[shader("compute")][numthreads(8,8,1)]
void smoothPass(uint3 group:SV_DispatchThreadID) {
    int3 id=int3(group);
    int2 blocks=pointBlocks();
    Place place;
    if(any(id.xy>=blocks) || !placeAt(id,place)) return;
    // Along a surface seen at a flat angle two blocks reach far, and would smear a contact shadow.
    float block=4./occlusion.up.w*(parallelView()?1.:dot(place.p,occlusion.forward.xyz));
    float sum=0.,squares=0.,weights=0.,weights2=0.;
    [loop] for(int k=0;k<50;++k) {
        int2 d=int2((k>>1)%5,(k>>1)/5)-2;
        int3 other=int3(id.xy+d,k&1);
        Place near;
        if(any(other.xy<0) || any(other.xy>=blocks) || !placeAt(other,near)) continue;
        float w=pointBeside(place,near,d)*saturate(2.-distance(near.p,place.p)/(3.*block)),v=f16tof32(raw[pointIndex(other)]);
        sum+=w*v;
        squares+=w*v*v;
        weights+=w;
        weights2+=w*w;
    }
    float mean=sum/max(weights,1.e-9);
    uint at=pointCount()+2u*pointIndex(id);
    raw[at]=f32tof16(mean)|(f32tof16(max(0.,squares/max(weights,1.e-9)-mean*mean))<<16u);
    raw[at+1u]=asuint(max(weights*weights/max(weights2,1.e-9)-1.,0.));
}
#endif

#ifdef FILTER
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
#ifdef AT_POINTS
    float depth=dot(p,occlusion.forward.xyz);
    float3 n=normalize(cross(tangent(px,p,int2(1,0),occlusion.right.xyz),tangent(px,p,int2(0,1),-occlusion.up.xyz)));
    if(dot(n,parallelView()?-occlusion.forward.xyz:-p)<0.) n=-n;
    // The key of a point is linear on the screen along a plane. Its slope follows from the normal.
    PointView view;
    view.parallel=parallelView();
    view.pixel=float2(px)+.5;
    view.key=depthKey(z);
    float lean=view.parallel?dot(n,occlusion.forward.xyz):-dot(n,p);
    view.slope=float2(-dot(n,occlusion.right.xyz),dot(n,occlusion.up.xyz))/(occlusion.up.w*(abs(lean)>1.e-6?lean:1.e-6));
    view.face=n;
    view.off=view.parallel?abs(lean):abs(lean)*view.key;
    float mean=0.,variance=0.,others=0.,weights=0.,closest=0.;
    [loop] for(uint k=0u;k<8u;++k) {
        float near;
        uint at;
        float w=pointWeight(view,pointStart(),pointBlocks(),k,at,near);
        if(w<=0.) continue;
        at=pointCount()+2u*((at-pointStart())/pointStride);
        mean+=w*f16tof32(raw[at]&0xffffu);
        variance+=w*f16tof32(raw[at]>>16u);
        others+=w*asfloat(raw[at+1u]);
        weights+=w;
        closest=max(closest,near);
    }
    // No point near the plane of this pixel: the light of the probes as it is.
    mean=lerp(CLEAR_FIELD,mean/max(weights,1.e-30),smoothstep(.06,.17,closest));
    variance/=max(weights,1.e-30);
    others=max(others/max(weights,1.e-30),.02);
    float spread=0.;
#else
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
    float variance=max(0.,squares/max(weights,1.e-9)-mean*mean),others=max(weights*weights/max(weights2,1.e-9)-1.,.02);
    float depth=dot(p,occlusion.forward.xyz);
#endif
    bool rays=occlusion.depth.w>0.;
    float visibility=min(1.,mean);
    uint frames=0u;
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
                    float scale=4.*max(max(mean,value/kept),.25);
                    margin=3.*sqrt((variance+scale*scale*(.004+.06/others))/others);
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
