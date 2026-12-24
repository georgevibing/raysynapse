// Layered focus blur of gpu::Pipeline (Quality::focusBlur). See docs/game-optics.md.
//
// Reads the finished linear picture and the depth beside it, so temporal filtering is over and no
// noise is left to hide. Everything but the last draw works in half the pixels:
//   focusHalf    colour with the signed blur radius: below zero in front of the sharp distance
//   focusLevel   three smaller copies, for the wide blurs
//   focusTiles   the widest near and far radius in each 16x16 tile
//   focusSpread  how far a near surface can reach into each tile
//   focusGather  what lies behind the sharp distance, and what lies in front of it with its coverage
//   psFocus      blends both over the picture
// A sample adds its light to every pixel that its own disc covers, over the area of that disc, so a
// lamp keeps its light and a sharp surface never leaks. Nine neighbouring pixels share nine turns of the
// ring pattern. The last draw averages each 3x3 block, which holds every turn once: no pattern is left.

struct FocusFrame {
    float4 size; // xy the view, zw the layers, in pixels
    float4 lens; // x sharp distance, y radius at an endless distance, z largest radius, w reach in tiles
};
[[vk::binding(0,0)]] ConstantBuffer<FocusFrame> focus : register(b0);
static const int FOCUS_TILE=16;
static const float FOCUS_BOUND=65000.; // Below the largest value of the format.
static const float FOCUS_FAINT=1./32.; // The least share that a texel of the layer behind can have.

// Radius in pixels of the view. A pixel without depth is the sky.
float focusRadius(float depth) {
    float ratio=depth>0. ? focus.lens.x/depth : 0.;
    return clamp(focus.lens.y*(1.-ratio),-focus.lens.z,focus.lens.z);
}
// From sharp to blurred between 1/2 and 5/2 pixels of the view.
float focusRamp(float radius) { return smoothstep(.5,2.5,radius); }

#ifdef COMPUTE
[[vk::binding(6,0)]] [format("rgba16f")] WTexture2D<float4> focusOut : register(u0);

// One texel for four. Bright texels say how wide it blurs, since their light is what shows.
//  - With a near surface in it, the block is that surface over part of its area. The plain average holds
//    the right light: the part it does not cover shows what lies behind.
//  - Otherwise sharp texels stay out. They lie in front, so their colour must not enter the layers.
// A texel below zero has a radius and no colour to give: it touches a sharp edge.
float4 focusMerge(float4 a,float4 b,float4 c,float4 d) {
    static const float3 LUMA=float3(.2126,.7152,.0722);
    static const float4 ONES=float4(1,1,1,1);
    float4 radii=float4(a.w,b.w,c.w,d.w), known=float4(a.r>=0.,b.r>=0.,c.r>=0.,d.r>=0.);
    bool near=min(min(a.w,b.w),min(c.w,d.w))<-.5;
    float4 blurred=near ? saturate(-radii) : saturate(radii);
    if(dot(blurred,ONES)<1e-3) blurred=ONES;
    float4 share=near ? known : blurred*known;
    float total=dot(share,ONES);
    if(total<=0.) return float4(-1,-1,-1,dot(blurred,radii)/dot(blurred,ONES));
    share/=total;
    float4 glow=(float4(dot(a.rgb,LUMA),dot(b.rgb,LUMA),dot(c.rgb,LUMA),dot(d.rgb,LUMA))+1e-3)*known*blurred;
    if(dot(glow,ONES)<=0.) glow=blurred;
    return float4(a.rgb*share.x+b.rgb*share.y+c.rgb*share.z+d.rgb*share.w,dot(glow,radii)/dot(glow,ONES));
}
#endif

#ifdef HALF
[[vk::binding(1,0)]] Texture2D<float4> focusPicture : register(t0);
[[vk::binding(2,0)]] Texture2D<float4> focusDepth : register(t1); // Depth in alpha.
[shader("compute")][numthreads(8,8,1)]
void focusHalf(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=focus.size.zw)) return;
    int2 home=int2(id.xy)*2, last=int2(focus.size.xy)-1;
    float radii[16];
    [unroll] for(int i=0;i<16;++i)
        radii[i]=.5*focusRadius(focusDepth.Load(int3(clamp(home+int2(i%4,i/4)-1,int2(0,0),last),0)).w);
    float4 texel[4];
    [unroll] for(int k=0;k<4;++k) {
        int x=k%2, y=k/2, at=(y+1)*4+x+1;
        // Antialiasing spreads a silhouette over a pixel, so the nearest surface around it owns a texel.
        float nearest=radii[at];
        [unroll] for(int n=0;n<9;++n) nearest=min(nearest,radii[at+(n/3-1)*4+n%3-1]);
        texel[k]=float4(clamp(focusPicture.Load(int3(min(home+int2(x,y),last),0)).rgb,0.,FOCUS_BOUND),nearest);
        if(abs(nearest)<min(.5,.5*radii[at])) texel[k]=float4(-1,-1,-1,radii[at]);
    }
    focusOut.Store(id.xy,focusMerge(texel[0],texel[1],texel[2],texel[3]));
}
#endif

#ifdef LEVEL
[[vk::binding(1,0)]] Texture2D<float4> focusFiner : register(t0);
[shader("compute")][numthreads(8,8,1)]
void focusLevel(uint3 id:SV_DispatchThreadID) {
    uint w,h;
    focusFiner.GetDimensions(w,h);
    if(any(id.xy>=(uint2(w,h)+1u)/2u)) return;
    int2 last=int2(int(w),int(h))-1, p=int2(id.xy)*2;
    focusOut.Store(id.xy,focusMerge(focusFiner.Load(int3(min(p,last),0)),focusFiner.Load(int3(min(p+int2(1,0),last),0)),
                                    focusFiner.Load(int3(min(p+int2(0,1),last),0)),focusFiner.Load(int3(min(p+int2(1,1),last),0))));
}
#endif

#ifdef TILES
[[vk::binding(1,0)]] Texture2D<float4> focusLayer : register(t0);
[shader("compute")][numthreads(8,8,1)]
void focusTiles(uint3 id:SV_DispatchThreadID) {
    int2 size=int2(focus.size.zw), tiles=(size+FOCUS_TILE-1)/FOCUS_TILE;
    if(any(int2(id.xy)>=tiles)) return;
    float near=0., far=0.;
    for(int y=0;y<FOCUS_TILE;++y) {
        for(int x=0;x<FOCUS_TILE;++x) {
            float radius=focusLayer.Load(int3(min(int2(id.xy)*FOCUS_TILE+int2(x,y),size-1),0)).w;
            near=max(near,-radius);
            far=max(far,radius);
        }
    }
    focusOut.Store(id.xy,float4(near,far,0,0));
}
#endif

#ifdef SPREAD
[[vk::binding(1,0)]] Texture2D<float4> focusOwn : register(t0);
[shader("compute")][numthreads(8,8,1)]
void focusSpread(uint3 id:SV_DispatchThreadID) {
    int2 tiles=(int2(focus.size.zw)+FOCUS_TILE-1)/FOCUS_TILE, home=int2(id.xy);
    if(any(home>=tiles)) return;
    int reach=clamp(int(focus.lens.w),0,10);
    float near=0.;
    for(int y=-reach;y<=reach;++y) {
        for(int x=-reach;x<=reach;++x) {
            int2 p=home+int2(x,y);
            if(any(p<0) || any(p>=tiles)) continue;
            // Two tiles closer than it is: one for where the pixels lie in both, one for the filtering.
            float away=float(max(max(abs(x),abs(y))-2,0)*FOCUS_TILE), radius=focusOwn.Load(int3(p,0)).x;
            if(radius>away) near=max(near,radius);
        }
    }
    focusOut.Store(id.xy,float4(near,focusOwn.Load(int3(home,0)).y,0,0));
}
#endif

#ifdef GATHER
[[vk::binding(1,0)]] Texture2D<float4> focusLevel0 : register(t0);
[[vk::binding(2,0)]] Texture2D<float4> focusLevel1 : register(t1);
[[vk::binding(3,0)]] Texture2D<float4> focusLevel2 : register(t2);
[[vk::binding(4,0)]] Texture2D<float4> focusLevel3 : register(t3);
[[vk::binding(5,0)]] Texture2D<float4> focusNear : register(t4); // From focusSpread.
[[vk::binding(7,0)]] [format("rgba16f")] WTexture2D<float4> focusFront : register(u1);
[[vk::binding(8,0)]] SamplerState focusEdges : register(s0);

// A sample of the level whose texels fill the gaps between the samples.
float4 focusSample(float2 at,int level) {
    int2 last=(int2(focus.size.zw)+(1<<level)-1)/(1<<level)-1;
    int3 p=int3(clamp(int2(floor(at/float(1<<level))),int2(0,0),last),0);
    if(level==0) return focusLevel0.Load(p);
    if(level==1) return focusLevel1.Load(p);
    if(level==2) return focusLevel2.Load(p);
    return focusLevel3.Load(p);
}
struct FocusRings {
    float radius, spacing, soft;
    int count, level;
    float2 turn; // Where this pixel's pattern starts, along and across a ring, in [0, 1).
};
// Ring k holds 8k samples, so every sample stands for the same area.
FocusRings focusRings(float radius,int2 pixel) {
    FocusRings r;
    r.radius=max(radius,1.);
    r.count=r.radius<3. ? 2 : r.radius<8. ? 3 : r.radius<32. ? 4 : 5;
    r.spacing=r.radius/(float(r.count)+.5);
    r.level=clamp(int(floor(log2(max(r.spacing*.75,1.)))),0,3);
    r.soft=float(1<<r.level);
    int index=(pixel.x%3)+3*(pixel.y%3);
    r.turn=lerp(float2(.5,.5),float2((float(index)+.5)/9.,(float((index*4)%9)+.5)/9.),saturate(r.radius*.5-.5));
    return r;
}
float2 focusOffset(FocusRings r,int ring,int step) {
    // Each ring starts a golden angle further on, so no line of samples runs outwards.
    float angle=(float(step)+r.turn.x)*(6.2831853/float(max(8*ring,1)))+2.3999632*float(ring);
    return float2(cos(angle),sin(angle))*(r.spacing*(float(ring)+(ring==0 ? .5*r.turn.y : r.turn.y-.5)));
}
// How much of a disc of this radius covers a point that far away.
float focusCovers(float radius,float away,float soft) { return saturate((radius-away)/soft+.5); }

[shader("compute")][numthreads(8,8,1)]
void focusGather(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=focus.size.zw)) return;
    int2 pixel=int2(id.xy);
    float2 centre=float2(pixel)+.5;
    float4 own=focusLevel0.Load(int3(pixel,0));
    uint across,down;
    focusNear.GetDimensions(across,down);
    float near=focusNear.SampleLevel(focusEdges,centre/(float(FOCUS_TILE)*float2(float(across),float(down))),0).x;

    float4 behind=float4(0,0,0,0), front=float4(0,0,0,0);
    [branch] if(own.w>.25) {
        // A surface less blurred than this one lies in front of it and covers its own disc. One further
        // back shows only as far as this surface is blurred.
        FocusRings r=focusRings(own.w,pixel);
        float3 sum=float3(0,0,0);
        float total=0.;
        for(int ring=0;ring<=r.count;++ring) {
            for(int step=0;step<max(8*ring,1);++step) {
                float2 offset=focusOffset(r,ring,step);
                float4 tap=focusSample(centre+offset,r.level);
                float radius=min(tap.w,own.w);
                if(radius<=.25 || tap.r<0.) continue;
                float weight=focusCovers(radius,length(offset),r.soft)/max(radius*radius,1.);
                sum+=tap.rgb*weight;
                total+=weight;
            }
        }
        behind=float4(total>0. ? sum/total : max(own.rgb,0.),1.);
    }
    // Beside a near surface a sharp pixel shows itself through the part of the lens that stays free. Its small
    // weight keeps it out of the blurred texels around it.
    if(near>.25 && abs(own.w)<=.25 && own.r>=0.) behind=float4(own.rgb,1.)*FOCUS_FAINT;
    [branch] if(near>.25) {
        FocusRings r=focusRings(near,pixel);
        float3 sum=float3(0,0,0), hidden=float3(0,0,0);
        float covered=0., whole=0., all=0., open=0.; // covered fades in with the radius, whole does not.
        for(int ring=0;ring<=r.count;++ring) {
            for(int step=0;step<max(8*ring,1);++step) {
                float2 offset=focusOffset(r,ring,step);
                float away=length(offset);
                float4 tap=focusSample(centre+offset,r.level);
                bool known=tap.r>=0.;
                tap.rgb=max(tap.rgb,0.);
                all+=focusCovers(r.radius,away,r.soft);
                float radius=-tap.w;
                if(radius>.25) {
                    float share=focusCovers(radius,away,r.soft)*(r.radius*r.radius/max(radius*radius,1.)), weight=share*focusRamp(2.*radius);
                    sum+=tap.rgb*weight;
                    covered+=weight;
                    whole+=share;
                }
                // Under a near surface: what its surroundings show further back.
                if(own.w<-.25 && known) {
                    float weight=saturate((tap.w-own.w)/-own.w*2.-.5);
                    hidden+=tap.rgb*weight;
                    open+=weight;
                }
            }
        }
        if(covered>0.) front=float4(sum/covered,1.)*saturate(covered/max(all,1e-3));
        if(own.w<-.25) {
            // The lens leaves 1-whole free, and there the background shows. While the blur fades in, the layer
            // in front lacks whole-covered. That part is the surface itself and not what lies behind it.
            float3 self=max(own.rgb,0.);
            float full=saturate(whole/max(all,1e-3));
            behind=float4(open>0. ? lerp(self,hidden/open,saturate((1.-full)/max(1.-front.a,1e-3))) : self,1.);
        }
    }
    focusOut.Store(id.xy,behind);
    focusFront.Store(id.xy,front);
}
#endif

#ifdef DISPLAY
[[vk::binding(1,0)]] Texture2D<float4> focusBehind : register(t0);
[[vk::binding(2,0)]] Texture2D<float4> focusInFront : register(t1);
[[vk::binding(3,0)]] Texture2D<float4> focusReach : register(t2); // From focusSpread.
[[vk::binding(4,0)]] Texture2D<float4> focusDepths : register(t3); // Depth in alpha.
[[vk::binding(8,0)]] SamplerState focusClamp : register(s0);

// The layer at a point given in its own pixels, averaged over a 3x3 block whose outer weights are
// share: 0 keeps plain filtering. Two filtered samples an axis give the four weights.
float4 focusBlock(Texture2D<float4> layer,float2 at,float share) {
    float2 base=floor(at-.5), f=at-.5-base;
    float2 w0=share*(1.-f), w1=1.-f+share*f, w2=f+share*(1.-f), w3=share*f;
    float2 low=w0+w1, high=w2+w3;
    float2 a=(base-.5+w1/low)/focus.size.zw, b=(base+1.5+w3/max(high,1e-6))/focus.size.zw;
    float2 part=high/(low+high);
    return lerp(lerp(layer.SampleLevel(focusClamp,a,0),layer.SampleLevel(focusClamp,float2(b.x,a.y),0),part.x),
                lerp(layer.SampleLevel(focusClamp,float2(a.x,b.y),0),layer.SampleLevel(focusClamp,b,0),part.x),part.y);
}
// Blended over the picture: colour already multiplied by alpha. The alpha of the picture, which
// automatic exposure reads, stays as it is.
[shader("fragment")]
float4 psFocus(float4 position:SV_Position):SV_Target0 {
    float2 at=position.xy*.5;
    uint across,down;
    focusReach.GetDimensions(across,down);
    float near=focusReach.SampleLevel(focusClamp,at/(float(FOCUS_TILE)*float2(float(across),float(down))),0).x;
    // Half of this pixel and an eighth of each neighbour, so a silhouette keeps a smooth edge.
    int2 pixel=int2(position.xy), last=int2(focus.size.xy)-1;
    float place=focusRadius(focusDepths.Load(int3(pixel,0)).w), radius=abs(place), own=.5*focusRamp(radius);
    float close=focusRamp(-place);
    [unroll] for(int i=0;i<9;++i) {
        if(i==4) continue;
        int2 side=int2(i%3,i/3)-1;
        float beside=focusRadius(focusDepths.Load(int3(clamp(pixel+side,int2(0,0),last),0)).w);
        if(i%2==1) own+=.125*focusRamp(abs(beside));
        close=max(close,focusRamp(-beside));
    }
    // The layer in front already holds all of a near surface, so little of the sharp one may stay below it.
    // That goes for the pixel around it too, which antialiasing gave a part of its colour. Depth has steps
    // where the picture is smooth, and they would show.
    own=max(own,close);
    if(near<=.25 && own<=0.) discard;
    float4 behind=focusBlock(focusBehind,at,saturate(radius*.25-.5));
    float4 front=focusBlock(focusInFront,at,saturate(near*.5-.5));
    own*=saturate(behind.a/FOCUS_FAINT);
    float3 base=behind.rgb/max(behind.a,1e-4)*own;
    float3 color=base*(1.-front.a)+front.rgb;
    // A wide blur is so smooth that the steps of an 8-bit display show as bands. Half a step of a fixed
    // pattern hides them.
    float light=dot(color,float3(.2126,.7152,.0722)), shown=max(sqrt(light/(1.+light)),.05);
    float pattern=frac(52.9829189*frac(dot(float2(pixel),float2(.06711056,.00583715))))-.5;
    return float4(color*(1.+pattern*.0086/shown),1.-(1.-own)*(1.-front.a));
}
#endif
