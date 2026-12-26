// Draws the clouds of the open sky.
//   COVER    csCloudCover    farthest surface that each traced pixel may show
//   MARCH    csCloudMarch    light and what is left of the light behind, one ray for many pixels
//   REBUILD  csCloudRebuild  puts these rays into a picture that lasts
//   CLOUDS_SHOWN             cloudsOver(), for the passes that lay them over the sky and over surfaces
// Light is exposed in all results. See docs/open-sky.md.
#include "open-sky-cloud-light.slang"

// One value for each pixel and frame that spreads well over both.
float cloudGrain(uint2 pixel,float turn) {
    return frac(52.9829189*frac(dot(float2(pixel),float2(.06711056,.00583715)))+turn*.618034);
}

#ifdef COVER
[[vk::binding(12,0)]] Texture2D<float> sceneDepth : register(t7);
[[vk::binding(30,0)]] [format("r32f")] WTexture2D<float> coverOut : register(u0);
[numthreads(8,8,1)]
void csCloudCover(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=lamp.trace.xy)) return;
    float2 wide=sky.screen.xy/lamp.trace.xy; int2 last=int2(sky.screen.xy)-1;
    float far=0.;
    [loop] for(int i=0;i<16;++i) {
        int2 p=clamp(int2((float2(id.xy)+(float2(i&3,i>>2)+.5)/4.)*wide),0,last);
        float z=sceneDepth.Load(int3(p,0)), d=(lamp.depth.y-z*lamp.depth.w)/(z*lamp.depth.z-lamp.depth.x);
        far=max(far,d>0. && d<1e6 ? d*.001 : 1e6);
    }
    coverOut.Store(id.xy,far);
}
#endif

#ifdef MARCH
[[vk::binding(11,0)]] Texture3D<float4> depths : register(t6);
[[vk::binding(14,0)]] StructuredBuffer<float4> skylight : register(t9);
[[vk::binding(15,0)]] Texture2D<float> cover : register(t10);
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> traceOut : register(u0);
[[vk::binding(31,0)]] [format("rgba16f")] WTexture2D<float4> tracePlacesOut : register(u1);

static const float CREASE=.4; // What a crease in thick cloud gets of the light from everywhere.
// Kilometres along a ray where clouds can be, or an empty span.
float2 cloudSpan(float h,float mu) {
    float2 l=cloudLevels();
    float r=sky.ground.w, b=(r+h)*mu;
    float2 c=(l-h)*(2.*r+h+l), under=b*b+c; // under.x for the lower shell, under.y for the upper.
    if(under.y<=0.) return float2(0,-1);
    float2 root=sqrt(max(0.,under));
    float from, to;
    if(h<l.x) { from=root.x-b; to=root.y-b; if(skyGround(h,mu)>0.) return float2(0,-1); }
    else {
        from=h>l.y ? (mu<0. ? -b-root.y : -1.) : 0.;
        if(from<0.) return float2(0,-1);
        to=mu<0. && under.x>0. ? -b-root.x : root.y-b;
    }
    return float2(from,to);
}
float3 skylightAt(uint row,float k) {
    float x=clamp(k*8.-.5,0.,7.); uint a=uint(x), b=min(a+1u,7u);
    return lerp(skylight[8u*row+a].rgb,skylight[8u*row+b].rgb,x-float(a));
}
[numthreads(8,8,1)]
void csCloudMarch(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=lamp.trace.xy)) return;
    float2 pixel=(float2(id.xy)+lamp.trace.zw)*sky.screen.xy/lamp.trace.xy;
    float3 ray=skyRay(pixel); float stretch=length(ray); float3 d=ray/stretch;
    float h=max(.0005,sky.eye.w);
    float2 span=cloudSpan(h,d.y);
    float range=lamp.march.z;
    span.y=min(span.y,range);
    // Surfaces in front of every cloud hide them. Nothing else shortens a ray, or the outline of a hill would stay
    // behind in the picture that lasts.
    float far=0.;
    [loop] for(int i=0;i<9;++i) far=max(far,cover.Load(int3(clamp(int2(id.xy)+int2(i%3,i/3)-1,0,int2(lamp.trace.xy)-1),0)));
    if(span.y<=span.x || far*stretch<span.x) {
        traceOut.Store(id.xy,float4(0,0,0,1));
        // The last lane says that nothing is known here, or that there is no cloud to know.
        tracePlacesOut.Store(id.xy,float4(range,1e4,0,span.y>span.x ? 0. : 1.));
        return;
    }
    float c=dot(d,lamp.toLight.xyz);
    CloudLook look=cloudLook(c);
    float foot=length(sky.up.xyz)*2.*sky.screen.w*lamp.rebuilt.z; // Width of a rebuilt pixel at one kilometre.
    float2 l=cloudLevels();
    uint2 grainAt=uint2(pixel/lamp.rebuilt.z);
    float grain=cloudGrain(grainAt,0.);
    float left=1., t=span.x, first=-1., weights=0., places=0., glow=0.;
    float3 light=0, behind=0; bool inside=false;
    float2 before=0; // The last place outside and how far the surface was from it.
    int steps=int(lamp.march.x), live=int(lamp.march.w);
    [loop] for(int i=0;i<steps;++i) {
        if(t>=span.y || left<.01) break;
        float there=skyHeight(h,d.y,t);
        float3 p=float3(sky.eye.x*.001+d.x*t,there,sky.eye.z*.001+d.z*t);
        float ds=(.003+.0037*t)*lamp.march.y;
        if(!inside) {
            float reach=cloudReach(p);
            if(reach>.5*ds) { t+=reach; continue; }
        }
        ds=min(ds*(2.-left),span.y-t); // Longer where less of it is seen.
        // What is seen of a thick step is its front, so its light is worked out there.
        float s=inside ? t+min(.5*ds,.025) : t;
        there=skyHeight(h,d.y,s);
        p=float3(sky.eye.x*.001+d.x*s,there,sky.eye.z*.001+d.z*s);
        CloudHere here=cloudAt(p,max(foot*s,.001));
        float loss=here.loss*CLOUD_TURNED*smoothstep(range,.8*range,s);
        if(!inside) {
            // Come close to the surface and begin right on it, so that rays beside each other see the same depth.
            if(loss<=.01) { before=float2(t,here.gap); t+=max(.25*ds,.8*here.gap); continue; }
            if(before.y>0. && here.gap<0.) t=lerp(before.x,t,before.y/(before.y-here.gap));
            inside=true;
            continue;
        }
        if(loss<=.01) { inside=false; before=0; }
        else {
            float opaque=1.-exp(-loss*ds);
            float3 q=p;
            if(first<0.) first=s;
            float deep=0., at=0., slope=1.; bool turned=false;
            // Each is twice as long as the last, and all together reach past a texel of the light volume.
            float size=max(max(live<4 ? .016 : .012,.35*foot*s),cloudDepthsWidth(q)*(live<4 ? .17 : .08));
            [loop] for(int k=0;k<live;++k) { // Sections toward the light, each longer than the last.
                float long=size*(k==0 ? 1. : k==1 ? 2. : k==2 ? 4. : 8.);
                float3 a=q+lamp.toLight.xyz*(at+.5*long);
                CloudHere there=cloudAt(a,max(foot*s,.5*long));
                deep+=there.loss*CLOUD_TURNED*long; at+=long;
                // The way out of the cloud gets longer or shorter toward the light: that is how its surface stands.
                float far=at-.5*long;
                if(!turned && (far>.02 || k==live-1)) { slope=clamp((there.gap-here.gap)/far,-1.,1.); turned=true; }
            }
            float4 beyond=cloudDepths(depths,q+lamp.toLight.xyz*at), around=cloudDepths(depths,q);
            float own=deep+beyond.x, all=max(own,beyond.x+beyond.y);
            float k=saturate((there-l.x)/(l.y-l.x));
            float tilt=clamp(((sky.ground.w+h)*lamp.toLight.y+s*c)/(sky.ground.w+there),-1.,1.);
            float3 beam=lamp.power.rgb*skyBeam(through,smooth,there,tilt,lamp.toLight.w)*beyond.w;
            float3 source=beam*cloudGlow(look,own,all,slope,here.kind,abs(tilt));
            behind=beam;
            // Sky and land light a cloud from everywhere, so only creases stay darker, where it is thick.
            float seen=lerp(1.,lerp(CREASE,1.15,here.fold),saturate(all/12.));
            source+=seen*lerp(lerp(skylightAt(2,k),skylightAt(1,k),beyond.w),skylightAt(0,k),around.z);
            light+=left*opaque*source;
            float w=left*opaque; weights+=w; places+=w*s;
            left*=1.-opaque;
        }
        t+=ds;
    }
    // A ray that ran out of light early lets nothing through.
    left=left<.01 ? 0. : (left-.01)/.99;
    light+=behind*cloudPeak(c)*left*(1.-left);
    float place=weights>0. ? places/weights : min(span.x,range);
    if(weights>0.) {
        // The air before the cloud, from the same sum as that of the sky and of surfaces.
        AirPhases p; p.sun=phaseHaze(dot(d,sky.sun.xyz)); p.moon=phaseHaze(dot(d,sky.moon.xyz));
        float3 air=0, open=1.; const int parts=8;
        [loop] for(int i=0;i<parts;++i) { float a=float(i)/parts, b=float(i+1)/parts; airOnward(h,d,p,a*a*place,b*b*place,air,open); }
        light=light*open+air*(1.-left);
    }
    traceOut.Store(id.xy,float4(min(skyColour(light)*sky.clock.w,6e4),left));
    tracePlacesOut.Store(id.xy,float4(place,first<0. ? 1e4 : first,glow,1));
}
#endif

#ifdef REBUILD
[[vk::binding(11,0)]] Texture2D<float4> trace : register(t6);
[[vk::binding(12,0)]] Texture2D<float4> tracePlaces : register(t7);
[[vk::binding(13,0)]] Texture2D<float4> last : register(t8);
[[vk::binding(14,0)]] Texture2D<float4> lastPlaces : register(t9);
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> cloudsOut : register(u0);
[[vk::binding(31,0)]] [format("rgba16f")] WTexture2D<float4> cloudPlacesOut : register(u1);
// Keeps thin parts sharp where the picture moves by parts of a pixel.
float4 cloudSharp(Texture2D<float4> image,float2 uv,float2 size) {
    float2 at=uv*size-.5, base=floor(at), f=at-base;
    float2 w0=f*(-.5+f*(1.-.5*f)), w1=1.+f*f*(-2.5+1.5*f), w2=f*(.5+f*(2.-1.5*f)), w3=f*f*(-.5+.5*f), w=w1+w2;
    float2 m=(base+.5+w2/w)/size, a=(base-.5)/size, b=(base+2.5)/size;
    float4 sum=image.SampleLevel(smooth,m,0)*w.x*w.y
        +image.SampleLevel(smooth,float2(a.x,m.y),0)*w0.x*w.y+image.SampleLevel(smooth,float2(b.x,m.y),0)*w3.x*w.y
        +image.SampleLevel(smooth,float2(m.x,a.y),0)*w.x*w0.y+image.SampleLevel(smooth,float2(m.x,b.y),0)*w.x*w3.y;
    return sum/(w.x*w.y+(w0.x+w3.x)*w.y+w.x*(w0.y+w3.y));
}
[numthreads(8,8,1)]
void csCloudRebuild(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=lamp.rebuilt.xy)) return;
    float2 uv=(id.xy+.5)/lamp.rebuilt.xy, at=uv*lamp.trace.xy-lamp.trace.zw, across=lamp.rebuilt.xy/lamp.trace.xy;
    int2 middle=int2(floor(at+.5)), end=int2(lamp.trace.xy)-1;
    float2 off=at-float2(middle);
    float4 soft=0, mean=0, second=0, low=1e9, high=-1e9;
    float known=0., weight=0., place=0., opaque=0., first=1e4, flash=0., open=1e4;
    [loop] for(int k=0;k<9;++k) {
        int2 d=int2(k%3,k/3)-1; int3 p=int3(clamp(middle+d,0,end),0);
        float4 c=trace.Load(p), q=tracePlaces.Load(p);
        if(q.w<=0.) continue;
        float2 far=max(0.,1.-abs(off-float2(d))); float w=far.x*far.y+1e-4;
        soft+=c*w; flash+=q.z*w; weight+=w;
        mean+=c; second+=c*c; low=min(low,c); high=max(high,c); known+=1.;
        float o=1.-c.a; place+=o*q.x; opaque+=o; first=min(first,q.y); open=min(open,q.x);
    }
    if(known<=0.) { // Behind land. Nothing here is ever shown.
        cloudsOut.Store(id.xy,float4(0,0,0,1)); cloudPlacesOut.Store(id.xy,float4(1e3,1e4,0,0));
        return;
    }
    soft/=weight; flash/=weight; mean/=known; second=sqrt(max(0.,second/known-mean*mean));
    place=opaque>.001 ? place/opaque : open;
    // Where the ray of this frame went through this very pixel, and how much it counts.
    float2 beside=max(0.,1.-abs(off*across)); float hit=beside.x*beside.y;
    if(tracePlaces.Load(int3(clamp(middle,0,end),0)).w<=0.) hit=0.;
    float4 now=trace.Load(int3(clamp(middle,0,end),0));
    // The same piece of air in the last picture.
    float3 ray=skyRay(uv*sky.screen.xy); ray/=length(ray);
    float3 v=(sky.eye.xyz-sky.previousEye.xyz)*.001-cloudDrift(0.)+ray*place;
    float z=dot(v,sky.previousForward.xyz);
    float2 ndc=float2(dot(v,sky.previousRight.xyz)/dot(sky.previousRight.xyz,sky.previousRight.xyz),dot(v,sky.previousUp.xyz)/dot(sky.previousUp.xyz,sky.previousUp.xyz))/max(z,1e-6);
    float2 was=ndc*float2(.5,-.5)+.5;
    float held=0.; float4 kept=soft;
    if(lamp.rebuilt.w>0. && sky.previousEye.w>0. && z>0. && all(was>0.) && all(was<1.)) {
        float4 n=lastPlaces.GatherAlpha(smooth,was);
        held=min(min(n.x,n.y),min(n.z,n.w));
        if(held>0.) {
            held=lastPlaces.SampleLevel(smooth,was,0).w;
            kept=cloudSharp(last,was,lamp.rebuilt.xy);
            // How far places that lie behind each other move apart, in rebuilt pixels.
            float3 moved=(sky.eye.xyz-sky.previousEye.xyz)*.001-cloudDrift(0.);
            float apart=length(moved-ray*dot(moved,ray))/max(place,.05)/(length(sky.up.xyz)*2./lamp.rebuilt.y);
            float room=lerp(3.,1.,saturate(apart));
            float4 a=max(low,mean-room*second), b=min(high,mean+room*second);
            // Few rays miss what is thin. Where nothing moves in front of something else, history knows better.
            float4 wide=(high-low)*.75*saturate(1.-2.*apart);
            if(apart<.5) { a=min(a,low-wide); b=max(b,high+wide); }
            float4 inside=clamp(kept,min(a,b),max(a,b));
            float wrong=saturate(4.*abs(inside.a-kept.a));
            held*=1.-.75*wrong; kept=inside;
        }
    }
    float share=held>0. ? hit/(held+hit) : 0.;
    float4 result=lerp(kept,now,share);
    held=min(held>0. ? held+hit : max(.3*hit,.05),max(1.,lamp.rebuilt.w));
    cloudsOut.Store(id.xy,float4(max(result.rgb,0.),saturate(result.a)));
    cloudPlacesOut.Store(id.xy,float4(place,first,flash,held));
}
#endif

#ifdef CLOUDS_SHOWN
[[vk::binding(11,0)]] Texture2D<float4> clouds : register(t6);
[[vk::binding(12,0)]] Texture2D<float4> cloudPlaces : register(t7);
// The clouds between the eye and a surface `far` kilometres away along the ray: light, and what is left behind it.
float4 cloudsOver(float2 uv,float far) {
    float4 c=clouds.SampleLevel(smooth,uv,0);
    float4 p=cloudPlaces.SampleLevel(smooth,uv,0);
    if(far>=1e5 || c.a>=1.) return c;
    // Thinned evenly from the first cloud on, so that the mean place is right.
    float share=1.-exp(-max(0.,far-p.y)/max(.01,p.x-p.y));
    share=min(1.,share*1.02);
    float left=lerp(1.,c.a,share);
    return float4(c.rgb*share,left);
}
#endif
