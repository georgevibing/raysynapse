#ifdef PAGE_CAST
#include "mesh.slang"

struct PageDraw {
    Transform matrix;
    float4 motion;
};
[[vk::binding(0,0)]] ConstantBuffer<PageDraw> pageVP : register(b0);

#ifdef CLUSTERS
Varying vsPage(uint index:SV_VertexID) {
    uint id,key;
    Input v=clusterCorner(index,id,key);
#else
Varying vsPage(Input v,uint id:OBJECT_NUMBER) {
#endif
    Varying o=vertex(v,id,pageVP.matrix);
    // Deformation stores previous position in the vertex colour and packs the colour.
    if(pageVP.motion.x>=0 && o.id>=uint(max(0.,pageVP.motion.x))) o.color=vertexColor(v.color);
    return o;
}

#ifdef SOLID_PAGE
// Keep the caster transform and precise clip calculation identical to vsPage.
// With no coverage test only position crosses the rasterizer.
float4 vsSolidPage(Input v,uint id:OBJECT_NUMBER) : SV_Position {
    return vertex(v,id,pageVP.matrix).clip;
}
#endif

void psPage(Varying i
#ifdef MATERIAL
            ,bool front:SV_IsFrontFace
#endif
) {
    Instance a=instances[i.id];
#ifdef MATERIAL
    Surface s=readSurface(i.uv,i.color,i.normal,i.tangent,front,a);
    hostSurface(s,a,i.position,i.normal,i.tangent,i.uv,i.color,front);
#else
    float alpha=albedo.Sample(wrap,i.uv).a*i.color.a*a.base.a;
    if(alpha<a.surface.w) discard;
#ifdef LOBE_SHADOW
    if(lobeShadowCut(a)) discard;
#endif
#endif
}

#else
// Match engine/render/shadow-pages.hpp. All roots remain resident.
// An unused table entry is distinct from a missing fine page.
// The depth comparison amplifies small projection differences. Match
// native caster arithmetic through the receiver and its per-tap depths.
// WGSL has no equivalent contraction control.
#if defined(WEB) || defined(PAGE_TEST)
#define PAGE_PRECISE
#else
#define PAGE_PRECISE precise
#endif
static const uint PAGE_SUN=0xffffffffu;
static const uint PAGE_POINT=0xfffffffeu;
[[vk::binding(7,0)]] StructuredBuffer<uint> shadowTable : register(t2,space1);
#ifndef PAGE_TEST
[[vk::binding(8,0)]] DepthTexture2DArray shadowAtlas : register(t3,space1);
[[vk::binding(9,0)]] SamplerComparisonState shadowCompare : register(s1);
[[vk::binding(10,0)]] SamplerState shadowNearest : register(s2);

// Fitting and texel offsets use the logical viewport. Normalised texture
// coordinates always use the physical, possibly larger, reserved layer.
float pageLayerWidth() {
    uint w,h,layers;
    shadowAtlas.GetDimensions(w,h,layers);
    return float(w);
}
float pageCompare(float2 uv,uint layer,float refDepth) {
    uv*=float(shadowTable[0])/pageLayerWidth();
    return shadowAtlas.SampleCmpLevelZero(shadowCompare,float3(uv,layer),refDepth);
}
float4 pageGather(uint2 base,uint layer) {
    float2 uv=(float2(base)+1.)/pageLayerWidth();
    return shadowAtlas.Gather(shadowNearest,float3(uv,layer));
}
float pageDepth(uint2 texel,uint layer) {
    return shadowAtlas.Load(int4(texel,layer,0));
}
#endif

float4 pageColumn(uint p) {
    return asfloat(uint4(shadowTable[p],shadowTable[p+1],shadowTable[p+2],shadowTable[p+3]));
}

Transform pageMatrix(uint face) {
    Transform m;
    m.x=pageColumn(face);
    m.y=pageColumn(face+4);
    m.z=pageColumn(face+8);
    m.w=pageColumn(face+12);
    return m;
}

// Every tap compares with the receiver's plane extended to it, then moved toward the light by
// as much as the plane moved (reach + |reach|). Where the plane recedes from the light the
// reference stays at the receiver's own depth, so a lit face that rises in a concave crease
// beside it is not taken for a blocker. The receiver's own position is compared exactly.
// `rise` ends that allowance PAGE_RISE texels above the receiver. On a plane that lies almost along
// the light it had no end, and light came through any roof. At 32 texels the widest tap still
// reaches its own plane 5 degrees off the light, and the four middle taps 2 degrees off it.
static const float PAGE_RISE=32.;
// Compiling a filter slows every page receiver, even where the spread is zero.
// Select one per program. 0 is the full disk, 1 the compact tent and 2 bilinear.
#ifndef PAGE_FILTER
#define PAGE_FILTER 0
#endif
// A receiver of skin or cloth and a body with a skeleton set this to 1 before their lookups. See pageSoft.
static float pageContact=0.;
#if PAGE_FILTER==0
// Contact-hardening filter. Nine gathers provide the blocker search and
// filter samples together. Bilinear weights reproduce the hard path at
// contact. A continuous disk footprint is bounded by the four-texel guard.
float pageSoft(float2 at,uint layer,float refDepth,float2 slope,float rise,float spread,float texels) {
    float2 pixel=at-.5;
    float2 f=frac(pixel);
    uint2 base=uint2(floor(pixel))-2u;
    // A gather is ordered bottom-left, bottom-right, top-right, top-left.
    // Taper the search to zero where the integer anchor advances.
    // The second loop needs only which samples are lit. One bit each keeps 36 floats out of the
    // registers, which every receiver would otherwise pay for.
    uint low=0u,high=0u;
    float sum=0.,blocked=0.;
    [unroll] for(uint j=0;j<3;++j) [unroll] for(uint i=0;i<3;++i) {
        uint2 ij=uint2(i,j)*2u;
        float4 texels=pageGather(base+ij,layer);
        float4 x=float4(0,1,1,0)+float(ij.x)-2.-f.x;
        float4 y=float4(1,1,0,0)+float(ij.y)-2.-f.y;
        float4 wx=(3.-abs(x))*(3.-abs(y));
        // Each soft tap uses the same receiver plane as the hard filter.
        float4 reach=x*slope.x+y*slope.y;
        PAGE_PRECISE float4 reference=refDepth+min(reach+abs(reach),rise);
        float4 gap=max(0.,texels-saturate(reference));
        float4 lit=step(gap,0.);
#ifdef ENGINE_EXPERIMENTAL_VULKAN
        // Explicit packing avoids requiring SPV_KHR_integer_dot_product for Vulkan 1.1.
        uint4 visible=uint4(lit);
        uint bits=visible.x|(visible.y<<1)|(visible.z<<2)|(visible.w<<3);
#else
        uint bits=dot(uint4(lit),uint4(1,2,4,8));
#endif
        uint at4=(j*3u+i)*4u;
        if(at4<32u) low|=bits<<at4;
        else high=bits;
        sum+=dot(wx,gap);
        blocked+=dot(wx,1.-lit);
    }
    if(blocked<=0.) return 1.;
    if((low|high)==0u) return 0.;
    float4 centre=float4((uint4(low)>>uint4(16,17,18,19))&1u);
    float hard=lerp(lerp(centre.w,centre.z,f.x),lerp(centre.x,centre.y,f.x),f.y);
    float gap=sum/blocked,radius=min(2.5,spread*gap);
    // Once a cascade's shadow has left its caster, a cone hides the texel steps. It needs a
    // narrower edge than a disk. At contact the hard edge keeps small casters grounded.
    // One stray sample at a shadow's tip must not darken a pixel alone. The samples' weights add up
    // to 81, and a straight edge 1.5 texels away already covers 18.
    // On a body, on skin and on cloth the caster that touches is a chin, an arm or a strap, whose edge
    // would show the steps and crawl as the body turns. There the disk is wide from the start.
    float away=max(smoothstep(2.,6.,texels*gap),pageContact)*smoothstep(0.,18.,blocked);
    if(radius<=.25&&away<=0.) return hard;
    float outer=lerp(radius+.5,max(radius+.5,1.6+.9*pageContact),away),ramp=lerp(1.,clamp(3.5-radius,1.,2.),away);
    float lit=0.,area=0.;
    [unroll] for(uint j=0;j<3;++j) [unroll] for(uint i=0;i<3;++i) {
        float4 x=float4(0,1,1,0)+float(i*2u)-2.-f.x;
        float4 y=float4(1,1,0,0)+float(j*2u)-2.-f.y;
        float4 w=saturate((outer-sqrt(x*x+y*y))/ramp);
        uint at4=(j*3u+i)*4u;
        uint bits=at4<32u?low>>at4:high;
        lit+=dot(w,float4((uint4(bits)>>uint4(0,1,2,3))&1u));
        area+=dot(w,float4(1));
    }
    return lerp(hard,lit/max(area,1.e-6),max(away,smoothstep(.25,.95,radius)));
}
#elif PAGE_FILTER==1
// Four gathers estimate the blocker distance, the bilinear edge at contact and
// a 4x4 tent in one pass, so no sample stays live for a second loop.
float pageCompact(float2 at,uint layer,float refDepth,float2 slope,float rise,float spread) {
    float2 pixel=at-.5;
    float2 f=frac(pixel);
    uint2 base=uint2(floor(pixel))-1u;
    float hard=0.,wide=0.,sum=0.,blocked=0.;
    [unroll] for(uint j=0;j<2;++j) [unroll] for(uint i=0;i<2;++i) {
        uint2 ij=uint2(i,j)*2u;
        float4 texels=pageGather(base+ij,layer);
        float4 x=float4(0,1,1,0)+float(ij.x)-1.-f.x;
        float4 y=float4(1,1,0,0)+float(ij.y)-1.-f.y;
        float4 reach=x*slope.x+y*slope.y;
        PAGE_PRECISE float4 reference=refDepth+min(reach+abs(reach),rise);
        float4 gap=max(0.,texels-saturate(reference));
        float4 lit=step(gap,0.);
        float4 tent=(2.-abs(x))*(2.-abs(y));
        hard+=dot(saturate(1.-abs(x))*saturate(1.-abs(y)),lit);
        wide+=dot(tent,lit);
        sum+=dot(tent,gap);
        blocked+=dot(tent,1.-lit);
    }
    if(blocked<=0.) return 1.;
    return lerp(hard,wide/16.,smoothstep(.25,1.5,spread*sum/blocked));
}
#endif
// The page index is one-based. Neighbouring projections render a common
// four-texel guard band so the hardware comparison never clamps at a seam.
float pageRead(uint slot,float2 coord,float refDepth,float2 slope,float rise,float tolerance,float spread,float texels) {
    float2 at=coord*float(shadowTable[3])+4.;
    uint layer=slot-1u;
#if PAGE_FILTER==0
    if(spread>0.) return pageSoft(at,layer,refDepth,slope,rise,spread,texels);
#elif PAGE_FILTER==1
    if(spread>0.) return pageCompact(at,layer,refDepth,slope,rise,spread);
#endif
    if(abs(slope.x)+abs(slope.y)<=tolerance)
        return pageCompare(at/float(shadowTable[0]),layer,refDepth);
    // Compare each depth against its own receiver-plane intersection.
    // Moving the whole footprint toward the source would detach contacts.
    float2 pixel=at-.5;
    float2 f=frac(pixel);
    uint2 base=uint2(floor(pixel));
    float4 depth=float4(pageDepth(base,layer),pageDepth(base+uint2(1,0),layer),
                        pageDepth(base+uint2(0,1),layer),pageDepth(base+uint2(1,1),layer));
    float4 reach=float4(0,slope.x,slope.y,slope.x+slope.y)-dot(slope,f);
    PAGE_PRECISE float4 refs=refDepth+min(reach+abs(reach),rise);
    float4 lit=step(depth,saturate(refs));
    float2 rows=lerp(lit.xz,lit.yw,f.x);
    return lerp(rows.x,rows.y,f.y);
}

// Blend toward the root *only* beside a missing neighbour. Handle the
// missing diagonal too, otherwise a coarse corner can leave a bright pin.
float pageEdge(uint face,uint n,int2 cell,float2 coord) {
    float2 dist=min(coord,1.-coord)*float(shadowTable[3]);
    if(min(dist.x,dist.y)>=2.) return 1.;
    int2 stepCell=int2(coord.x<.5?-1:1,coord.y<.5?-1:1);
    int2 next=cell+stepCell;
    bool vx=next.x>=0&&next.x<int(n),vy=next.y>=0&&next.y<int(n);
    next=clamp(next,int2(0),int2(int(n)-1));
    float d=2.;
    if(vx&&dist.x<2.&&shadowTable[face+20u+uint(cell.y)*n+uint(next.x)]==0u) d=dist.x;
    if(vy&&dist.y<2.&&shadowTable[face+20u+uint(next.y)*n+uint(cell.x)]==0u) d=min(d,dist.y);
    if(vx&&vy&&shadowTable[face+20u+uint(next.y)*n+uint(next.x)]==0u)
        d=min(d,max(dist.x,dist.y));
    return smoothstep(0.,2.,d);
}

// texelBias is zero except on fitted sun cascades. There the depth tolerance is at least that share
// of a root texel, so a coarse cascade has no acne on curved receivers.
float pageFilter(uint face,Transform transform,float4 clip,float3 geometricNormal,float3 toLight,
                 float texelBias) {
    if(clip.w<=0 || clip.z<0 || clip.z>clip.w) return 0.;
    PAGE_PRECISE float2 uv=clip.xy/clip.w*float2(.5,-.5)+.5;
    // Projected depth is affine across a planar receiver, even on a
    // perspective face. Differentiate along the ray through the hit then
    // solve for the displacement to each tap on the original plane.
    float width=asfloat(shadowTable[face+17]);
    float3 right=float3(transform.x.x,transform.y.x,transform.z.x)*(.5*width);
    float3 up=float3(transform.x.y,transform.y.y,transform.z.y)*(.5*width);
    float4 ray=transform.apply(float4(toLight,0));
    PAGE_PRECISE float depth=clip.z/clip.w;
    float derivative=(ray.z-depth*ray.w)/clip.w;
    float cosine=dot(geometricNormal,toLight);
    float divisor=abs(cosine)<1.e-6?(cosine<0?-1.e-6:1.e-6):cosine;
    PAGE_PRECISE float2 slope=float2(-dot(geometricNormal,right),dot(geometricNormal,up))*
                 (derivative*clip.w*width/(float(shadowTable[3])*divisor));
    float tolerance=max(derivative*max(asfloat(shadowTable[2]),texelBias*width/float(shadowTable[3])),
                        depth*2.e-6);
    PAGE_PRECISE float refDepth=min(1.,depth+tolerance);
    // A face turned away from the light is in its own shadow, so nothing there needs the allowance.
    float rise=(cosine<0?0.:PAGE_RISE)*derivative*clip.w*width/float(shadowTable[3]);
    // For perspective depth the reversed-depth delta divided by receiver
    // depth equals (z_receiver - z_blocker) / z_blocker. For an orthographic
    // source convert depth back to metres and apply its angular radius.
    float spread=0.,texels=0.;
#if PAGE_FILTER!=2
    if(frame.filterData.w>0.) {
        float emitter=asfloat(shadowTable[face+18]);
        float world=emitter<0.?frame.filterData.w/(frame.filterData.x*derivative):emitter/depth;
        spread=world*float(shadowTable[3])/(clip.w*width);
    }
    if(texelBias>0.) {
        spread=max(spread,1.); // Keeps a point sun on the filtered path.
        // Turns a blocker's depth gap on a fitted cascade into texels, so its steps can be hidden.
        texels=float(shadowTable[3])/(derivative*width);
    }
#endif
    uint n=shadowTable[face+19];
    float weight=0.,fine=0.;
    // Keep a single filter body after driver inlining. A resident child
    // is tried first. Only the guard blend also needs the root.
    float2 at=uv*float(n);
    uint2 cell=min(uint2(max(float2(0),at)),n-1u);
    uint child=0u;
    if(n>1u) child=shadowTable[face+20u+cell.y*n+cell.x];
    [loop] for(uint level=child==0u?1u:0u;level<2u;++level) {
        bool detail=level==0u;
        uint slot=detail?child:shadowTable[face+16];
        float2 coord=detail?at-float2(cell):uv;
        float value=pageRead(slot,coord,refDepth,detail?slope/float(n):slope,
                             detail?rise/float(n):rise,tolerance*.25,detail?spread*float(n):spread,detail?texels*float(n):texels);
        if(!detail) return lerp(value,fine,weight);
        weight=pageEdge(face,n,int2(cell),coord);
        if(weight>=1.) return value;
        fine=value;
    }
    return fine;
}

// The last wide map of shadows::Options::sunReach ends softly at its border. shadows::WIDE_FADE.
float wideEnd(float value,float beyond,float edge) { return lerp(value,beyond,smoothstep(.9,1.,edge)); }

// Match shadows::detail::SunTiles. The record gives an origin, an extent and the
// address of a dense rectangle of one-based slots. A zero asks for the next level.
// The debug view asks for the first resident level. Hair asks for the gap to the nearest blocker.
float tiledSun(uint source,float3 p,float3 normal,float3 toLight,uint query=0u,float none=1.) {
    float4 plane=pageColumn(source+8u), x=pageColumn(source+12u), y=pageColumn(source+16u);
    float4 spans=pageColumn(source+24u);
    float depth=dot(plane.xyz,p)+plane.w, distance=asfloat(shadowTable[source+6u]);
    PAGE_PRECISE float2 point=float2(dot(x.xyz,p),dot(y.xyz,p));
    float2 offset=abs(point-float2(x.w,y.w));
    float edge=max(offset.x,offset.y);
    float fade=spans.y<0.?smoothstep(.9*distance,distance,depth):smoothstep(spans.y,1.1*spans.y,edge);
    if(fade>=1.) return none;
    float footprint=max(depth*asfloat(shadowTable[source+5u]),0.);
    uint level=uint(min(4.,ceil(log2(max(1.,footprint/spans.z)))));
    float pitch=spans.z*float(1u<<level);
    float blend=level<4u?smoothstep(.9*pitch,pitch,footprint):0.;
    uint next=level+1u;
    if(spans.y>0. && depth>.9*distance) {
        next=5u;
        blend=smoothstep(.9*distance,distance,depth);
    }
    if(depth>=distance) {
        level=edge>=1.1*spans.x?6u:5u;
        next=6u;
        blend=level==5u?smoothstep(spans.x,1.1*spans.x,edge):0.;
    }

    float cosine=dot(normal,toLight);
    float divisor=abs(cosine)<1.e-6?(cosine<0?-1.e-6:1.e-6):cosine;
    float result=none;
    bool second=false;
    [loop] for(uint i=level;i<7u;++i) {
        float texel=i<5u?spans.z*float(1u<<i):(i==5u?1.:2.);
        PAGE_PRECISE float2 grid=point*(spans.w/texel);
        uint record=source+28u+5u*i;
        int2 first=int2(asint(shadowTable[record]),asint(shadowTable[record+1u]));
        int2 cell=int2(floor(grid))-first;
        uint nx=shadowTable[record+2u], ny=shadowTable[record+3u];
        if(uint(cell.x)>=nx || uint(cell.y)>=ny) continue;
        uint slot=shadowTable[shadowTable[record+4u]+uint(cell.y)*nx+uint(cell.x)];
        if(slot==0u) continue;
        if(query==1u) return float(i);
        float4 z=pageColumn(source+63u+4u*(slot-1u));
        float derivative=dot(z.xyz,toLight);
        PAGE_PRECISE float2 slope=float2(-dot(normal,x.xyz),dot(normal,y.xyz))*(derivative/divisor);
        PAGE_PRECISE float receiver=dot(z.xyz,p)+z.w;
        float tolerance=max(derivative*max(asfloat(shadowTable[2]),asfloat(shadowTable[source+7u])*texel),receiver*2.e-6);
        float spread=0.,texels=0.;
#if PAGE_FILTER!=2
        texels=1./(derivative*texel);
        spread=max(1.,frame.filterData.w/frame.filterData.x*texels);
#endif
        float2 at=frac(grid);
        at.y=1.-at.y;
        float value;
#if defined(LOBES) && !defined(PAGE_TEST)
        if(query==2u) {
            float2 uv=at*float(shadowTable[3])+3.5;
            float2 part=frac(uv);
            uint2 base=uint2(floor(uv)-1.);
            float4 wx=hairWeights(part.x), wy=hairWeights(part.y);
            value=0.;
            [loop] for(uint k=0u;k<16u;++k) {
                uint2 tap=uint2(k&3u,k>>2);
                float gap=pageDepth(base+tap,slot-1u)-receiver-max(dot(slope*texel,float2(tap)-1.-part),0.);
                value+=wx[tap.x]*wy[tap.y]*max(gap,0.)/derivative;
            }
        } else
#endif
        value=pageRead(slot,at,saturate(receiver+tolerance),slope*texel,
                       (cosine<0.?0.:PAGE_RISE)*derivative*texel,tolerance*.25,spread,texels);
        result=second?lerp(result,value,blend):value;
        if(second || blend<=0. || i>=next) break;
        second=true;
        i=next-1u;
    }
    result=lerp(result,none,fade);
    uint previous=shadowTable[source+20u];
    [branch] if(query==0u && previous!=0u)
        result=lerp(cascadeSun(previous,p,normal,toLight),result,asfloat(shadowTable[source+21u]));
    return result;
}

float pageVisibility(uint id,float3 p,float3 geometricNormal,float3 toLight,
                     bool localOnly=false,bool relativeSpot=false,float3 relativePoint=float3(0)) {
    if(frame.reserved[2].x<=0 || frame.filterData.w<0) return 1.;
    uint entry=id==PAGE_SUN?4u:(id==PAGE_POINT?5u:8u+id);
    uint source=shadowTable[entry];
    if(source==0u) return 1.;
    [branch] if(id==PAGE_SUN && !localOnly && shadowTable[1]==0u)
        return tiledSun(source,p,geometricNormal,toLight);
#ifdef SAMPLE_CUTOUTS
    // Set::build always assigns cascades to the sun and a cube to the
    // built-in point. Avoid compiling all three filters for each call.
    uint kind=id==PAGE_SUN ? 3u : (id==PAGE_POINT ? 2u : shadowTable[source]);
#else
    uint kind=shadowTable[source];
#endif
    uint first=source+12u, stride=shadowTable[7];
    // A spot has one projection. A point evaluates the contributing cube
    // faces in axis order and a directional light walks its cascades.
    // A shared loop keeps the page filter at one call site for all three.
    float3 ray=-toLight;
    float3 w=0.;
    // Cascades fitted to the view: pick by containment in depth as well, fade
    // to lit toward sunDistance and leave anything beyond every cascade lit.
    // With wide maps (shadows::Options::sunReach) after them, fade to the first of those instead.
    bool fitted=false,wide=false;
    uint near=0u; // How many maps come before the wide ones.
    float texelBias=0.,fade=0.;
    if(kind==2u) {
        float3 axis=abs(ray);
        float peak=max(axis.x,max(axis.y,axis.z));
        if(peak<=0) return 0.;
        // The narrow overlap band fits inside the page guard.
        float overlap=2./(float(shadowTable[3])*float(shadowTable[source+2]));
        w=smoothstep(1.-overlap,1.,axis/peak);
    } else if(kind==3u) {
        if(localOnly) return 1.;
        fitted=shadowTable[source+4u]!=0u;
        wide=shadowTable[source+4u]>1u;
        near=shadowTable[source+1u]+1u-shadowTable[source+4u];
        if(fitted) {
            float4 plane=pageColumn(source+8u);
            float viewDepth=dot(plane.xyz,p)+plane.w;
            fade=smoothstep(asfloat(shadowTable[source+5u]),asfloat(shadowTable[source+6u]),viewDepth);
            if(fade>=1. && !wide) return 1.;
            texelBias=asfloat(shadowTable[source+7u]);
        }
    }
    uint count=kind==1u?1u:(kind==2u?3u:shadowTable[source+1]);
    float previous=0.,blend=0.,total=0.,result=fitted?1.:0.;
    [loop] for(uint i=wide&&fade>=1.?near:0u;i<count;++i) {
        uint index=i;
        if(kind==2u) {
            if(w[i]<=0.) continue;
            index=2u*i+(ray[i]<0?1u:0u);
        }
        uint face=first+stride*index;
        Transform m=pageMatrix(face);
        // Preserve the eye-relative hit on reconstructed spots.
        // Preserve the near plane in the reversed projection.
        if(kind==1u&&relativeSpot) {
            m.w=float4(0.,0.,m.w.z,0.);
            p=relativePoint;
        }
        PAGE_PRECISE float4 clip=m.apply(float4(p,1));
        float edge=max(abs(clip.x),abs(clip.y));
        // A fitted cascade is left through its depth range as through its sides: blended.
        if(fitted) edge=max(edge,abs(2.*clip.z/clip.w-1.));
        if(fitted&&edge>1.&&blend>0.) {
            // The next fitted cascade does not reach this point. Keep the finer one.
            result=previous;
            break;
        }
        if(kind==3u&&edge>1.&&blend==0.) continue;
        float value=pageFilter(face,m,clip,geometricNormal,toLight,texelBias);
        if(kind==1u) return value;
        if(kind==2u) total+=w[i]*value;
        else {
            bool last=i+1u==count;
            if(wide&&last) value=wideEnd(value,1.,edge);
            if(blend<=0. && edge>.85 && !last) {
                previous=value;
                blend=smoothstep(.85,1.,edge);
                continue;
            }
            result=blend>0. ? lerp(previous,value,blend) : value;
            if(!wide || i>=near || fade<=0.) break;
            previous=result;
            blend=fade;
            i=near-1u;
        }
    }
    if(kind==2u) return total/(w.x+w.y+w.z);
    // A receiver beyond the conservative root violates the host's bounds.
    // Beyond fitted cascades it is simply out of shadow range.
    return wide ? result : lerp(result,1.,fade);
}

#if defined(LOBES) && !defined(PAGE_TEST)
// Metres between a point and what the light meets first on its way there, in one projection of a light and
// averaged over a few texels. Texels beside the point count from its own plane.
float hairFace(uint face,Transform transform,float4 clip,float3 n,float3 toLight,float texelBias) {
    n*=dot(n,toLight)<0 ? -1. : 1.; // A card casts no shadow on its own back.
    float width=asfloat(shadowTable[face+17]), size=float(shadowTable[3]);
    bool parallel=asfloat(shadowTable[face+18])<0;
    float3 right=float3(transform.x.x,transform.y.x,transform.z.x)*(.5*width);
    float3 up=float3(transform.x.y,transform.y.y,transform.z.y)*(.5*width);
    float4 ray=transform.apply(float4(toLight,0));
    float depth=clip.z/clip.w, derivative=max((ray.z-depth*ray.w)/clip.w,1e-12), cosine=dot(n,toLight);
    // Over one texel of the coarse page.
    float2 slope=float2(-dot(n,right),dot(n,up))*(derivative*clip.w*width*saturate(5*cosine)/(size*max(cosine,.1)));
    float receiver=depth+derivative*max(asfloat(shadowTable[2]),texelBias*width/size);
    uint pages=shadowTable[face+19], slot=shadowTable[face+16];
    float2 at=clip.xy/clip.w*float2(.5,-.5)+.5;
    if(pages>1u) {
        float2 fine=at*float(pages);
        uint2 cell=min(uint2(max(float2(0),fine)),pages-1u);
        uint child=shadowTable[face+20u+cell.y*pages+cell.x];
        if(child!=0u) {
            slot=child;
            at=fine-float2(cell);
            slope/=float(pages);
        }
    }
    at=at*size+3.5;
    float2 part=frac(at);
    uint2 base=uint2(max(floor(at)-1,0.));
    float4 wx=hairWeights(part.x), wy=hairWeights(part.y);
    float sum=0;
    [loop] for(uint k=0u;k<16u;++k) {
        uint2 step=uint2(k&3u,k>>2);
        float gap=max(pageDepth(base+step,slot-1u)-receiver-max(dot(slope,float2(step)-1-part),0.),0.);
        // Depth in perspective is one over the distance.
        gap=parallel ? gap/derivative : gap/(depth+gap)*depth/derivative;
        sum+=wx[step.x]*wy[step.y]*gap;
    }
    return sum;
}
// Metres of hair, or of anything else, that the light of a page set crosses to a point. `none` where the light
// has no shadow, or past the end of it.
float hairPages(uint id,float3 p,float3 n,float3 toLight,float none) {
    if(frame.reserved[2].x<=0 || frame.filterData.w<0) return none;
    uint source=shadowTable[id==PAGE_SUN?4u:(id==PAGE_POINT?5u:8u+id)];
    if(source==0u) return none;
    if(id==PAGE_SUN && shadowTable[1]==0u) return tiledSun(source,p,n,toLight,2u,none);
    uint kind=shadowTable[source], first=source+12u, stride=shadowTable[7];
    if(kind!=3u) {
        uint face=first;
        if(kind==2u) {
            float3 away=abs(toLight);
            uint axis=away.x>=max(away.y,away.z)?0u:(away.y>=away.z?1u:2u);
            face+=stride*(2u*axis+(toLight[axis]>0?1u:0u));
        }
        Transform m=pageMatrix(face);
        float4 clip=m.apply(float4(p,1));
        if(clip.w<=0 || any(abs(clip.xy)>clip.w)) return none;
        return hairFace(face,m,clip,n,toLight,0.);
    }
    float fade=0,texelBias=0;
    bool wide=shadowTable[source+4u]>1u;
    uint near=shadowTable[source+1u]+1u-shadowTable[source+4u];
    if(shadowTable[source+4u]!=0u) {
        float4 plane=pageColumn(source+8u);
        fade=smoothstep(asfloat(shadowTable[source+5u]),asfloat(shadowTable[source+6u]),dot(plane.xyz,p)+plane.w);
        texelBias=asfloat(shadowTable[source+7u]);
    }
    if(fade>=1. && !wide) return none;
    uint count=shadowTable[source+1u];
    float result=none,previous=0,blend=0;
    [loop] for(uint i=wide&&fade>=1.?near:0u;i<count;++i) {
        uint face=first+stride*i;
        Transform m=pageMatrix(face);
        float4 clip=m.apply(float4(p,1));
        float edge=max(max(abs(clip.x),abs(clip.y)),abs(2.*clip.z-1.));
        if(edge>1.) {
            if(blend<=0.) continue;
            result=previous;
            break;
        }
        float value=hairFace(face,m,clip,n,toLight,texelBias);
        bool last=i+1u==count;
        if(wide&&last) value=wideEnd(value,none,edge);
        result=blend>0. ? lerp(previous,value,blend) : value;
        if(blend<=0. && edge>.85 && !last) {
            previous=value;
            blend=smoothstep(.85,1.,edge);
            continue;
        }
        if(!wide || i>=near || fade<=0.) break;
        previous=result;
        blend=fade;
        i=near-1u;
    }
    return wide ? result : lerp(result,none,fade);
}
#endif

// pageVisibility for a sun whose cascades are fitted to the view and one page each, with the same
// result. It never asks what kind of light it has, looks for no finer page and divides by no w: a
// parallel light has none. See detail::wholeSun.
float fittedSun(float3 p,float3 geometricNormal,float3 toLight) {
    uint source=shadowTable[4];
    if(frame.reserved[2].x<=0 || frame.filterData.w<0 || source==0u) return 1.;
    [branch] if(shadowTable[1]==0u) return tiledSun(source,p,geometricNormal,toLight);
    return cascadeSun(source,p,geometricNormal,toLight);
}

float cascadeSun(uint source,float3 p,float3 geometricNormal,float3 toLight) {
    float4 plane=pageColumn(source+8u);
    float fade=smoothstep(asfloat(shadowTable[source+5u]),asfloat(shadowTable[source+6u]),dot(plane.xyz,p)+plane.w);
    bool wide=shadowTable[source+4u]>1u; // The last maps reach far around the camera.
    if(fade>=1. && !wide) return 1.;
    float texelBias=asfloat(shadowTable[source+7u]), size=float(shadowTable[3]);
    uint count=shadowTable[source+1u], stride=shadowTable[7], near=count+1u-shadowTable[source+4u];
    float cosine=dot(geometricNormal,toLight);
    float divisor=abs(cosine)<1.e-6?(cosine<0?-1.e-6:1.e-6):cosine;
    float result=1.,previous=0.,blend=0.;
    [loop] for(uint i=wide&&fade>=1.?near:0u;i<6u;++i) { // shadows::MAX_FITTED + WIDE_MAPS
        if(i>=count) break;
        uint face=source+12u+stride*i;
        Transform m=pageMatrix(face);
        PAGE_PRECISE float3 clip=m.apply(float4(p,1)).xyz;
        float edge=max(max(abs(clip.x),abs(clip.y)),abs(2.*clip.z-1.));
        if(edge>1.) {
            if(blend<=0.) continue;
            result=previous; // The next cascade does not reach this point. Keep the finer one.
            break;
        }
        // As in pageFilter.
        float width=asfloat(shadowTable[face+17u]);
        float derivative=dot(float3(m.x.z,m.y.z,m.z.z),toLight);
        PAGE_PRECISE float2 slope=float2(-dot(geometricNormal,float3(m.x.x,m.y.x,m.z.x)*(.5*width)),
                                         dot(geometricNormal,float3(m.x.y,m.y.y,m.z.y)*(.5*width)))*
                                  (derivative*width/(size*divisor));
        float tolerance=max(derivative*max(asfloat(shadowTable[2]),texelBias*width/size),clip.z*2.e-6);
        float spread=0.,texels=0.;
#if PAGE_FILTER!=2
        texels=size/(derivative*width);
        spread=1.;
        if(frame.filterData.w>0.) spread=max(1.,frame.filterData.w/(frame.filterData.x*derivative)*size/width);
#endif
        float value=pageRead(shadowTable[face+16u],clip.xy*float2(.5,-.5)+.5,min(1.,clip.z+tolerance),slope,
                             PAGE_RISE*derivative*width/size,tolerance*.25,spread,texels);
        bool last=i+1u==count;
        if(wide&&last) value=wideEnd(value,1.,edge);
        if(blend<=0. && edge>.85 && !last) {
            previous=value;
            blend=smoothstep(.85,1.,edge);
            continue;
        }
        result=blend>0. ? lerp(previous,value,blend) : value;
        if(!wide || i>=near || fade<=0.) break;
        previous=result;
        blend=fade;
        i=near-1u; // On to the first wide map.
    }
    return wide ? result : lerp(result,1.,fade);
}
#undef PAGE_PRECISE
#endif
