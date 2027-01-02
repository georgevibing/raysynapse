// Ambient occlusion of gpu::Pipeline, two compute passes after the camera pass.
// HORIZON: ground-truth ambient occlusion (Jimenez et al. 2016) from the depth the
// camera pass wrote, one value and a normal per pixel. FILTER: a depth- and
// normal-aware 5 x 5 filter that cancels the 4 x 4 noise pattern, then temporal
// accumulation along the motion target. The next frame's camera pass reads the
// result (transport.slang, occlusionScale). ambient-occlusion.hpp holds the CPU
// twin of this kernel that the portable tests check. See docs/ambient-occlusion.md.
// AT_POINTS: rays start at the light points of the view (points.slang) and not at every pixel. SMOOTH filters them
// between points and FILTER reads the points around a pixel, then its history.

#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
#include "vulkan-half.slang"
#endif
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
// other rays they include. ambient-occlusion.hpp, occlusionRaw.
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

#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
#include "panel-history.slang"
// Checked once per view on the CPU.
#ifdef AT_POINTS
bool panelMode(uint base) { return (lightSet[base+10u]&32u)!=0u; }
uint panelDraw() {
    uint base=uint(occlusion.depth.w);
    return lightSet[base+36u+48u*lightSet[base+12u]+30u];
}
#if defined(HORIZON) || defined(FILTER)
bool panelHistory() {
    if(occlusion.temporal.z<=0.) return false;
    uint end=uint(extent().x)*uint(extent().y);
    return history[end+22u]==PANEL_HISTORY && history[end+23u]==panelDraw();
}
#endif
#endif
// The placement pass zeroes the second key before it tries to place another surface.
// Only the first point may borrow that word of raw, and only if the second lane exits.
#if defined(AT_POINTS) && (defined(SMOOTH) || defined(HORIZON))
bool vacantPartner(int3 point) {
    if(point.z!=0) return false;
    uint partner=pointIndex(point)+pointCount()/2u;
    return lightSet[pointStart()+pointStride*partner]==0u;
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
// OcclusionQuality::traced. Ratio of the light at a pixel to the light of the probes around it (diffuse-grid.slang).
// One ray looks for a surface nearby and one goes to each emitter, which adds the soft shadows and contact of small
// objects. A quarter of the ratio, 0 to 2.5, replaces visibility.
#ifndef AT_POINTS
[[vk::binding(6,0)]] StructuredBuffer<uint> lightSet : register(t3);
#endif
#define FIELD_ONLY 1
#include "diffuse-grid.slang"
#ifdef CONTACT_QUERY
#define FIELD_QUERY 1
#define DIFFUSE_QUERY 1
RaytracingAccelerationStructure diffuseScene : register(t5);
StructuredBuffer<float4> fieldVertices : register(t6);
StructuredBuffer<uint> fieldIndices : register(t7);
#endif
#include "diffuse-rays.slang"
#if defined(SKY) || defined(WEATHER)
#define CLOUD_SHADE 1
[[vk::binding(8,0)]] StructuredBuffer<uint2> cloudMap : register(t4);
#endif
#include "cloud-shade.slang"
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
#ifdef AT_POINTS
// Same-screen history is only a work hint. Never import last frame's radiance
// or hit result here. Reset views and incompatible layouts get the original ray.
bool partialPanel(int2 px,float depth,float3 n) {
    if(!panelHistory()) return false;
    uint width=uint(extent().x);
    uint old=history[uint(px.y)*width+uint(px.x)];
    float z=panelDepth(old,n);
    float openness=panelVisibility(old);
    // Ignore the outer 1/32 of the decoded visibility range.
    return z>0. && depth>0. && abs(z-depth)<=.0015*depth+.0005 &&
        openness>1./32. && openness<31./32.;
}
struct PanelPath {
    float3 direction;
    float distance,solid;
    float firstSweep;
};
PanelPath panelPath(uint source,uint emitter,float3 from,float2 uv) {
    PanelPath ray;
    emitterPoint(source,emitter,from,uv,ray.direction,ray.distance,ray.solid);
    ray.firstSweep=ray.distance+1.;
    if(ray.solid>0.) {
        uint info=lightSet[source+23u];
        float3 inv=inverseDirection(ray.direction);
        [branch] if(lightSet[source+11u]!=0u) {
            float start;
            if(interval(from,inv,gridRGB(source+13u),gridRGB(source+32u),ray.distance+.0002,start))
                ray.firstSweep=start;
            return ray;
        }
        [loop] for(uint m=0;m<lightSet[info+31u];++m) {
            uint word=info+32u+8u*m;
            float start;
            if(interval(from,inv,gridRGB(word),gridRGB(word+4u),ray.distance+.0002,start))
                ray.firstSweep=min(ray.firstSweep,start);
        }
    }
    return ray;
}
// Estimate a visibility change at the midpoint of a rigid translation.
// Sample the derivative at neighbouring displacements with symmetric weights.
// The first channel always uses the actual box position.
float3 translatedPanel(uint source,uint emitter,float3 from,PanelPath ray,float weight,uint slot,bool spare) {
    [branch] if(ray.firstSweep>=ray.distance+.0002) {
        float distance=ray.distance;
        uint h=firstSurface(source,slot,from,ray.direction,distance);
        return float3(h==miss || h==emitter?weight:0.,weight,0.);
    }
    uint at=gridShape(source,slot);
    SurfaceBound box=gridBound(at+28u);
    float3 inv=inverseDirection(box.local(ray.direction)),r=box.radii();
    float3 a=box.local(from-gridRGB(at+45u)),b=box.local(from-gridRGB(at));
    float t;
    bool now=interval(b,inv,-r,r,ray.distance,t);
    bool then=interval(a,inv,-r,r,ray.distance,t);
    float delta=(then?1.:0.)-(now?1.:0.);
    if(spare) {
        float3 step=b-a;
        bool before=interval(a-step,inv,-r,r,ray.distance,t);
        bool after=interval(b+step,inv,-r,r,ray.distance,t);
        delta=.25*(delta+(before?1.:0.)-(after?1.:0.));
    }
    [branch] if(now && delta==0.) return float3(0.,weight,0.);
    float limit=ray.distance;
    uint hit=firstSurface(source,slot,from,ray.direction,limit);
    if(hit!=miss && hit!=emitter) return float3(0.,weight,0.);
    return weight*float3(now?0.:1.,1.,delta);
}

// Return visible, incident and mover weights. A stationary occluder in
// front of the sweep shields the history even if the full path crossed it.
float3 panelWeights(uint source,uint emitter,float3 from,float3 normal,PanelPath ray,bool spare) {
    float weight=min(250.,ray.solid*max(0.,dot(normal,ray.direction))/OCCLUSION_PI);
    if(weight<=0.) return 0.;
    uint moved=lightSet[source+11u];
    [branch] if(moved!=0u) return translatedPanel(source,emitter,from,ray,weight,moved-1u,spare);
    float limit=ray.distance;
    uint hit=firstSurface(source,miss,from,ray.direction,limit);
    return weight*float3(hit==miss || hit==emitter ? 1.:0.,1.,ray.firstSweep<limit+.0002 ? 1.:0.);
}
#endif

#endif
float bright(float3 c) { return dot(c,float3(.2126,.7152,.0722)); }
// Light of the emitters at p, one ray to each. Skips those with a negligible share.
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
#if defined(RAYSYNAPSE_EXPERIMENTAL_PANEL_GI) && defined(AT_POINTS)
// Sample a cosine hemisphere from the real receiver. A direct hit
// on a sampled lamp carries no emitted energy because the other estimator owns it.
float secondaryReturn(uint base,float3 p,float3 from,float3 n,float3 v,float2 noise) {
    uint info=lightSet[base+23u];
    float4 sun=gridVector(info+20u),power=gridVector(info+24u);
    float2 r=frac(noise.yx+float2(.37,.71));
    float3 side=normalize(abs(n.y)<.9?cross(n,float3(0,1,0)):cross(n,float3(1,0,0)));
    float spread=sqrt(r.x),turn=2.*OCCLUSION_PI*r.y;
    float3 d=side*(spread*cos(turn))+cross(n,side)*(spread*sin(turn))+n*sqrt(1.-r.x);
    uint emitter=lightSet[base+12u],lamp=gridShape(base,emitter),axis=lightSet[lamp+19u];
    float4 face=gridVector(lamp+4u+4u*axis);
    float sideOfLamp=dot(p-gridRGB(lamp),face.xyz);
    bool behind=sideOfLamp*asfloat(lightSet[lamp+23u])<0. || abs(sideOfLamp)<=face.w;
    // On the first draw one distant hit can colour a whole patch. Start from the probes and replace only nearby paths,
    // as on the back of the lamp.
    bool local=behind || !panelHistory();
    float reach=1.5*fieldSpacing(base,0u);
    float distance=local?reach:1.e5;
    float3 facing;
    bool back;
    uint id=fieldTrace(base,from,d,distance,facing,back);
    float rest=0.,known=0.,blend=1.;
    if(local) {
        FieldLight previous=fieldLight(base,p,n,v,1.e9);
        rest=previous.rest;
        if(id>=miss-1u) return rest;
        if(back) return rest*smoothstep(.6,1.,distance/reach);
        known=fieldToward(previous.far,d);
        blend=1.-distance*distance/(reach*reach);
        if(id==emitter) return max(0.,rest-known*blend);
    }
    if(id>=miss-1u || back || id==emitter) return 0.;
    float3 at=from+d*distance+facing*.003;
    FieldLight seen=fieldLight(base,at,facing,-d,.9*distance);
    float sky=power.x+power.y*max(0.,bright(gridRGB(info+4u)+gridRGB(info+8u)*facing.x+gridRGB(info+12u)*facing.y+gridRGB(info+16u)*facing.z));
    float light=seen.rest+lampLight(base,at,facing,frac(noise+.5),0.)+seen.sky*sky;
    float direct=sun.w*dot(facing,sun.xyz)/OCCLUSION_PI;
    if(direct>0. && reachesLight(base,miss,at,sun.xyz,1.e5)) light+=direct UNDER_CLOUDS(lightSet[base+10u],at);
    float arriving=light*bright(gridRGB(gridShape(base,id)+16u));
    return clamp(rest+(arriving-known)*blend,0.,65000.);
}

#endif
// Triangles are flat, but the camera uses smooth normals. Average the normals that belong to one curved surface around
// the pixel, a few random ones per frame. A real edge keeps its own.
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
#ifdef RAYSYNAPSE_EXPERIMENTAL_CONTACT_REUSE
// Evaluate this frame's light-point fit at the rounded contact normal. The fit includes
// receiver transmission and half precision packing. It approximates the unmasked probe
// field, particularly near occluders. Only valid without a separate emitter component.
FieldLight fromPoint(uint at,float3 n) {
    float4 coeffs[4];
    [unroll] for(uint j=0;j<4;++j)
        coeffs[j]=float4(fieldHalf(lightSet[at+2u+2u*j]),fieldHalf(lightSet[at+3u+2u*j]));
    uint form=lightSet[at+12u];
    float3 shape=float3(float2(form&2047u,(form>>11u)&2047u)*(1.5/2047.)-.5,float(form>>22u)/1023.);
    float4 value=fieldBend(coeffs[0],coeffs[1],coeffs[2],coeffs[3],shape.xxxy,shape.z,n);
    FieldLight result=(FieldLight)0;
    result.bounce=value.rgb;
    result.sky=saturate(value.w);
    result.rest=bright(value.rgb);
    result.far=float4(bright(coeffs[0].rgb),bright(coeffs[1].rgb),bright(coeffs[2].rgb),bright(coeffs[3].rgb));
    result.open=float4(coeffs[0].w,coeffs[1].w,coeffs[2].w,coeffs[3].w);
    return result;
}
#endif
// P lies on the surface, where the camera samples the probes. From is the origin of the rays.
float relight(float3 p,float3 from,float3 n,float3 v,float2 noise,uint index) {
    uint base=uint(occlusion.depth.w),info=lightSet[base+23u];
    float4 sun=gridVector(info+20u),power=gridVector(info+24u); // Ambient, environment and bounce strength.
    FieldLight field;
#ifdef RAYSYNAPSE_EXPERIMENTAL_CONTACT_REUSE
    [branch] if(occlusion.control.x<0. && lightSet[base+3u]==0u)
        field=fromPoint(pointStart()+pointStride*index,n);
    else
#endif
        field=fieldLight(base,p,n,v,1.e9);
    float sky=power.x+power.y*max(0.,bright(gridRGB(info+4u)+gridRGB(info+8u)*n.x+gridRGB(info+12u)*n.y+gridRGB(info+16u)*n.z));
    float whole=power.z*bright(field.bounce)+field.sky*sky;
    if(!(whole>1.e-7)) return 1.;
    float rest=power.z*field.rest+field.sky*sky;
    float lamps=power.z*lampLight(base,from,n,noise,.002*whole/max(power.z,1.e-6));
    // The light of a nearby surface replaces the light of the probes from its direction. The rest of their light stays,
    // because it already includes the ground and the walls.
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
        // Sampled from beside the hit, never from behind the surface that the ray left.
        FieldLight seen=fieldLight(base,at,facing,-d,.9*distance);
        float light=power.z*(seen.rest+lampLight(base,at,facing,frac(noise+.5),.01*whole/max(power.z,1.e-6)))+seen.sky*sky;
        float direct=power.z*sun.w*dot(facing,sun.xyz)/OCCLUSION_PI;
        if(direct>.01*whole && reachesLight(base,miss,at,sun.xyz,1.e5)) light+=direct UNDER_CLOUDS(lightSet[base+10u],at);
        float3 around=gridRGB(info+8u)*d.x+gridRGB(info+12u)*d.y+gridRGB(info+16u)*d.z;
        float beyond=power.x+power.y*max(0.,bright(gridRGB(info+4u)+1.5*around));
        float known=power.z*fieldToward(field.far,d)+min(1.,fieldToward(field.open,d))*beyond;
        rest=max(0.,rest+(light*bright(gridRGB(gridShape(base,id)+16u))-known)*(1.-close*close));
    }
    // Limits bright outliers where few neighbours are available for the filter.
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
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
    uint source=uint(occlusion.depth.w);
    [branch] if(panelMode(source)) {
        uint emitter=lightSet[source+12u],index=pointIndex(point);
        float3 from=at+n*(.004+.0015*depth);
        PanelPath a=panelPath(source,emitter,from,noise);
        bool pairedRay=false;
        bool spare=false;
        [branch] if(lightSet[source+11u]!=0u || lightSet[lightSet[source+23u]+31u]!=0u) spare=vacantPartner(point);
        float3 terms=panelWeights(source,emitter,from,round,a,spare);
        [branch] if(spare && partialPanel(place.pixel,depth,n)) {
            float2 reflected=1.-noise;
            PanelPath b=panelPath(source,emitter,from,reflected);
            // The test is symmetric under exchange of a and b. Looking only at
            // the first hit would preferentially pair dark or bright samples.
            if(a.firstSweep<a.distance+.0002 || b.firstSweep<b.distance+.0002) {
                float3 other=parallelView()?n:roundNormal(place.pixel,place.p,n,frac(reflected.yx+.5));
                terms=.5*(terms+panelWeights(source,emitter,from,other,b,spare));
                pairedRay=true;
            }
        }
        float bounce=secondaryReturn(source,at,from,round,toEye(place.p),noise);
        uint upper=f32tof16(clamp(bounce,0.,65504.))<<16u;
        // A marked point with a spare word stores the three means explicitly.
        // With a second surface the mark identifies a single affected path.
        bool mark=pairedRay || terms.z!=0.;
        if(mark && spare) {
            raw[index+pointCount()/2u]=f32tof16(terms.y)|(f32tof16(terms.z)<<16u);
            raw[index]=upper|0x80000000u|f32tof16(terms.x);
        } else {
            raw[index]=upper|(mark?0x80000000u:0u)|f32tof16(terms.x>0.?terms.y:-terms.y);
        }
        return;
    }
#endif
    uint index=pointIndex(point);
    raw[index]=f32tof16(.25*relight(at,at+n*(.004+.0015*depth),round,toEye(place.p),noise,index));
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
    raw[index]=f32tof16(.25*relight(at,at+n*(.004+.0015*depth),round,v,noise,index))|(encodeNormal(n)<<16u);
#else
    float visibility=horizonOpen(float2(px)+.5,p,n,v,noiseAt(px));
    raw[index]=f32tof16(visibility)|(encodeNormal(n)<<16u);
#endif
#endif
}
#endif

#ifdef SMOOTH
#ifndef WEB
// An 8 x 8 group decodes a 12 x 12 tile once for all its gathers. Include
// both surfaces and a two-block border. Both layers use the same neighbourhood.
// Each group stores 288 records of 44 bytes.
struct TileLight {
    float3 p;
    uint flags; // Bit zero means present. Bit one means a second surface.
    float3 n;
    float4 value;
};
groupshared TileLight tile[288];
void loadTile(uint at,int2 origin,int2 blocks) {
    int2 xy=origin+int2(int(at%12u),int(at/12u))-2;
    bool valid=all(xy>=0) && all(xy<blocks);
    uint index=pointIndex(int3(clamp(xy,int2(0),blocks-1),0));
    uint count=pointCount()/2u;
    uint key=pointStart()+pointStride*index;
    uint second=valid?lightSet[key+pointStride*count]:0u;
    [unroll] for(uint layer=0u;layer<2u;layer++) {
        TileLight item={float3(0.),0u,float3(0.),float4(0.)};
        if(layer==0u && second!=0u) item.flags=2u;
        uint where=key+layer*count*pointStride;
        uint w=layer==0u?lightSet[key]:second;
        if(valid && asfloat(w)>0.) {
            Place place;
            placeFrom(uint2(w,lightSet[where+1u]),xy,place);
            item.p=place.p;
            item.n=place.n;
            item.flags|=1u;
            uint term=raw[index+layer*count];
            float v=f16tof32(term&65535u);
            item.value=float4(v,v*v,0.,0.);
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
            if(panelMode(uint(occlusion.depth.w))) {
                float total=abs(v),affected=0.;
                if((term>>31u)!=0u) {
                    if(layer==0u && second==0u) {
                        uint more=raw[index+count];
                        total=f16tof32(more&65535u);
                        affected=f16tof32(more>>16u);
                    } else affected=lightSet[uint(occlusion.depth.w)+11u]!=0u?v:total;
                }
                item.value=float4(max(0.,v),total,f16tof32((term>>16u)&32767u),affected);
            }
#endif
        }
        tile[at+144u*layer]=item;
    }
}

void resolveTile(int3 id,uint centre) {
    uint slot=centre+144u*uint(id.z);
    if((tile[slot].flags&1u)==0u) return;
    Place place;
    place.pixel=0;
    place.p=tile[slot].p;
    place.n=tile[slot].n;
    float block=4./occlusion.up.w*(parallelView()?1.:dot(place.p,occlusion.forward.xyz));
    float4 sums=0.;
    float weights=0.,weights2=0.;
    [loop] for(int row=-2;row<=2;row++) {
        [unroll] for(int col=-2;col<=2;col++) {
            uint tap=uint(int(centre)+col+12*row);
            uint mask=tile[tap].flags;
            [unroll] for(uint layer=0u;layer<2u;layer++) {
                if(layer!=0u && (mask&2u)==0u) continue;
                uint k=tap+144u*layer;
                Place other;
                other.pixel=0;
                other.p=tile[k].p;
                other.n=tile[k].n;
                // An absent point has zero normal and hence zero weight.
                float w=pointBeside(place,other,int2(col,row))*saturate(2.-distance(other.p,place.p)/(3.*block));
                float4 value=tile[k].value;
                sums.x+=w*value.x;
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
                sums.yzw+=w*value.yzw;
#else
                sums.y+=w*value.x*value.x;
#endif
                weights+=w;
                weights2+=w*w;
            }
        }
    }
    float sum=sums.x,squares=sums.y;
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
    float indirect=sums.z,affected=sums.w;
    bool paired=panelMode(uint(occlusion.depth.w));
#endif
    float mean=sum/max(weights,1.e-9);
    uint at=pointCount()+2u*pointIndex(id);
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
    float second=squares/max(weights,1.e-9);
    raw[at]=f32tof16(mean)|(f32tof16(paired?second:max(0.,second-mean*mean))<<16u);
    raw[at+1u]=paired ? f32tof16(indirect/max(weights,1.e-9))|(f32tof16(affected/max(weights,1.e-9))<<16u)
        : asuint(max(weights*weights/max(weights2,1.e-9)-1.,0.));
#else
    raw[at]=f32tof16(mean)|(f32tof16(max(0.,squares/max(weights,1.e-9)-mean*mean))<<16u);
    raw[at+1u]=asuint(max(weights*weights/max(weights2,1.e-9)-1.,0.));
#endif
}

[shader("compute")][numthreads(8,8,1)]
void smoothPass(uint3 group:SV_GroupID,uint lane:SV_GroupIndex) {
    if(group.z!=0u) return;
    int2 origin=int2(group.xy)*8,blocks=pointBlocks();
    [loop] for(uint j=lane;j<144u;j+=64u) loadTile(j,origin,blocks);
    GroupMemoryBarrierWithGroupSync();
    uint x=lane&7u,y=lane>>3u;
    int2 xy=origin+int2(int(x),int(y));
    if(any(xy>=blocks)) return;
    [loop] for(int layer=0;layer<2;layer++) resolveTile(int3(xy,layer),26u+x+12u*y);
}
#else
// WebGPU uses the direct gather, because the tile exceeds its time budget there.
[shader("compute")][numthreads(8,8,1)]
void smoothPass(uint3 group:SV_DispatchThreadID) {
    int3 id=int3(group);
    int2 blocks=pointBlocks();
    Place place;
    if(any(id.xy>=blocks) || !placeAt(id,place)) return;
    // At a grazing view angle two blocks cover a long distance on the surface, which would smear a contact shadow.
    float block=4./occlusion.up.w*(parallelView()?1.:dot(place.p,occlusion.forward.xyz));
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
    float indirect=0.,affected=0.;
    bool paired=panelMode(uint(occlusion.depth.w));
    bool translated=paired && lightSet[uint(occlusion.depth.w)+11u]!=0u;
#endif
    float sum=0.,squares=0.,weights=0.,weights2=0.;
    [loop] for(int k=0;k<50;++k) {
        int2 d=int2((k>>1)%5,(k>>1)/5)-2;
        int3 other=int3(id.xy+d,k&1);
        Place near;
        if(any(other.xy<0) || any(other.xy>=blocks) || !placeAt(other,near)) continue;
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
        float w=pointBeside(place,near,d)*saturate(2.-distance(near.p,place.p)/(3.*block));
        uint index=pointIndex(other),term=raw[index];
        float v=f16tof32(term&65535u);
        if(paired) {
            float total=abs(v);
            indirect+=w*f16tof32((term>>16u)&32767u);
            if((term>>31u)!=0u) {
                if(vacantPartner(other)) {
                    uint more=raw[index+pointCount()/2u];
                    total=f16tof32(more&65535u);
                    affected+=w*f16tof32(more>>16u);
                } else {
                    // With one sample, a changed path gained its full weight
                    // if visible and lost the same weight if blocked.
                    affected+=w*(translated?v:total);
                }
            }
            sum+=w*max(0.,v);
            squares+=w*total;
        } else {
            sum+=w*v;
            squares+=w*(v*v);
        }
#else
        float w=pointBeside(place,near,d)*saturate(2.-distance(near.p,place.p)/(3.*block)),v=f16tof32(raw[pointIndex(other)]);
        sum+=w*v;
        squares+=w*v*v;
#endif
        weights+=w;
        weights2+=w*w;
    }
    float mean=sum/max(weights,1.e-9);
    uint at=pointCount()+2u*pointIndex(id);
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
    float second=squares/max(weights,1.e-9);
    raw[at]=f32tof16(mean)|(f32tof16(paired?second:max(0.,second-mean*mean))<<16u);
    raw[at+1u]=paired ? f32tof16(indirect/max(weights,1.e-9))|(f32tof16(affected/max(weights,1.e-9))<<16u)
        : asuint(max(weights*weights/max(weights2,1.e-9)-1.,0.));
#else
    raw[at]=f32tof16(mean)|(f32tof16(max(0.,squares/max(weights,1.e-9)-mean*mean))<<16u);
    raw[at+1u]=asuint(max(weights*weights/max(weights2,1.e-9)-1.,0.));
#endif
}
#endif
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
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
uint splitVersion() {
#ifdef AT_POINTS
    if(panelMode(uint(occlusion.depth.w))) return PANEL_HISTORY;
#endif
    return 0u;
}
#endif
void writeHeader(uint at) {
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
    field[at+22u]=splitVersion();
#ifdef AT_POINTS
    if(panelMode(uint(occlusion.depth.w))) field[at+23u]=panelDraw();
#endif
#endif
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
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
    uint end=uint(size.x)*uint(size.y);
    if(all(px==0)) writeHeader(end);
    bool compatible=occlusion.temporal.z>0. && history[end+22u]==splitVersion();
#ifdef AT_POINTS
    if(panelMode(uint(occlusion.depth.w))) compatible=panelHistory();
#endif
#else
    if(all(px==0)) writeHeader(uint(size.x)*uint(size.y));
#endif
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
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
    bool splitLamp=panelMode(uint(occlusion.depth.w));
    float mean=0.,variance=0.,others=0.,weights=0.,closest=0.,moved=0.;
#else
    float mean=0.,variance=0.,others=0.,weights=0.,closest=0.;
#endif
#ifdef RAYSYNAPSE_SCHEDULE_POINT_READS
    [ForceUnroll]
#else
    [loop]
#endif
    for(uint k=0u;k<8u;++k) {
        float near;
        uint at;
        float w=pointWeight(view,pointStart(),pointBlocks(),k,at,near);
        if(w<=0.) continue;
        at=pointCount()+2u*((at-pointStart())/pointStride);
        mean+=w*f16tof32(raw[at]&0xffffu);
        variance+=w*f16tof32(raw[at]>>16u);
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
        uint extra=raw[at+1u];
        others+=w*(splitLamp?f16tof32(extra&65535u):asfloat(extra));
        if(splitLamp) moved+=w*f16tof32(extra>>16u);
#else
        others+=w*asfloat(raw[at+1u]);
#endif
        weights+=w;
        closest=max(closest,near);
    }
    // No point near the plane of this pixel: use the light of the probes unchanged.
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
    if(panelMode(uint(occlusion.depth.w))) {
        if(closest<.06 || !(weights>0.)) {
            field[index]=packField(0.,0u,0.);
            return;
        }
        float open=variance>0.?saturate(mean/variance):0.;
        // Keep absolute bounce separate from the direct visibility estimate.
        // Encode visibility, residual light, age and depth in a single word.
        float bounce=others/max(weights,1.e-30);
        uint age=0u;
        float2 pair=float2(open,encodePanelBounce(bounce));
        if(compatible) {
            float4 motion=motionAt(px);
            if(motion.z>0.) {
                float2 uv=(float2(px)+.5)*occlusion.size.zw+motion.xy-occlusion.temporal.xy;
                float2 t=uv*occlusion.size.xy-.5, base=floor(t), f=t-base;
                float kept=0.;
                float2 old=0.;
                uint prior=3u;
                // Equal half depths in the motion target cannot resolve a change.
                // Use the receiver's depth in that case. Two independently rounded
                // depths can otherwise reject a whole stationary column.
                float previous=motion.z==motion.w ? depth : motion.z;
                [unroll] for(int i=0;i<4;++i) {
                    int2 q=int2(base)+int2(i&1,i>>1);
                    if(any(q<0) || any(q>=size)) continue;
                    uint packed=history[uint(q.y)*uint(size.x)+uint(q.x)];
                    float w=((i&1)!=0?f.x:1.-f.x)*((i>>1)!=0?f.y:1.-f.y);
                    float then=panelDepth(packed,n);
                    // Difference from this receiver's plane at this tap, including subpixel jitter.
                    // Approximate the previous projected gradient by the current one for this short step.
                    float ds=dot(view.slope,float2(q)-t);
                    float want=view.parallel?previous+ds:rcp(rcp(previous)+ds);
                    if(!(then>0. && want>0. && abs(then-want)<=.0015*want+.0005) || w<=0.) continue;
                    kept+=w;
                    old+=w*panelSignal(packed).xy;
                    if(w>.05) prior=min(prior,((packed>>7u)&1u)|((packed>>30u)&2u));
                }
                if(kept>.25) {
                    age=min(prior+1u,3u);
                    old/=kept;
                    bool translated=lightSet[uint(occlusion.depth.w)+11u]!=0u;
                    float shift=clamp(moved/max(variance,1.e-9),-1.,1.);
                    if(translated) {
                        // Only stationary receivers share this world-space segment.
                        // A point on the moving box can retain similar axial depth.
                        float2 displacement=abs(motion.xy-occlusion.temporal.xy)*occlusion.size.xy;
                        if(any(displacement>.25) || abs(depth-motion.z)>.0015*depth+.0005)
                            shift=1.;
                        else old.x=saturate(old.x+shift);
                    }
                    float2 change=abs(old-pair);
                    float2 alpha=lerp(float2(.10,.075),float2(.72,.50),smoothstep(float2(.18,.15),float2(.55,.35),change));
                    if(prior<3u) alpha=max(alpha,1./float(prior+2u));
                    // Keep a fresh contribution in proportion to the changed part of the footprint.
                    // Without matched poses, use the original swept fraction.
                    float risk=abs(shift);
                    alpha.x=max(alpha.x,risk/(1.+risk));
                    pair=lerp(old,pair,alpha);
                }
            }
        }
        // Stochastically round the two signals independently of the ray phase.
        uint phaseCode=index^(uint(occlusion.control.z)*0x9e3779b9u);
        phaseCode^=phaseCode>>16u;
        phaseCode*=0x7feb352du;
        phaseCode^=phaseCode>>15u;
        phaseCode*=0x846ca68bu;
        phaseCode^=phaseCode>>16u;
        field[index]=packPanel(pair,age,depth,n,phaseCode);
        return;

    } else {
        mean=lerp(CLEAR_FIELD,mean/max(weights,1.e-30),smoothstep(.06,.17,closest));
        variance/=max(weights,1.e-30);
    }
#else
    mean=lerp(CLEAR_FIELD,mean/max(weights,1.e-30),smoothstep(.06,.17,closest));
    variance/=max(weights,1.e-30);
#endif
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
    // The standard error of the weighted mean, not the spread of single pixels: the history may differ from this frame
    // only within the uncertainty of the mean.
    float spread=weights>0. ? sqrt(max(0.,squares/weights-mean*mean)*weights2)/weights : 0.;
    float variance=max(0.,squares/max(weights,1.e-9)-mean*mean),others=max(weights*weights/max(weights2,1.e-9)-1.,.02);
    float depth=dot(p,occlusion.forward.xyz);
#endif
    bool rays=occlusion.depth.w>0.;
    float visibility=min(1.,mean);
    uint frames=0u;
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
    [branch] if(compatible) {
#else
    [branch] if(occlusion.temporal.z>0.) {
#endif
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
                    // A single ray has no variance estimate, and noise grows with the light it carries.
                    float scale=4.*max(max(mean,value/kept),.25);
                    margin=3.*sqrt((variance+scale*scale*(.004+.06/others))/others);
                }
                float last=clamp(value/kept,visibility-margin,visibility+margin);
                [branch] if(rays) {
                    // A long history while nothing changes, and a short one after a change or in motion.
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
