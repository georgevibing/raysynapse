// Drawing of simulated fire and smoke, one program for each define. A volume is drawn in the screen rectangle of its
// box.
//   LAYER     depth of the scene for each pixel of the layer, alternating between the near and the far surface.
//   MARCH     light and transparency along each ray, cut at that depth.
//   SCENE     a copy of the picture behind, for heat refraction.
//   JOIN      composites the layer over the scene. Each sample uses the layer pixel with the closest depth.
//   SPARK_VS, SPARK_PS   sparks and ash on top, each a streak as long as its path during the exposure.
#include "types.slang"
#include "constants.slang"
#include "volume.slang"
[[vk::binding(13,0)]] ConstantBuffer<VolumeFrame> volume : register(b1);

#ifdef VS
float4 vsVolume(uint id:SV_VertexID):SV_Position {
    float2 uv=float2((id<<1)&2,id&2);
    return float4(uv*float2(2,-2)+float2(-1,1),.5,1);
}
#endif

#if defined(LAYER) || defined(JOIN) || defined(SPARK_PS)
#ifdef FOUR_SAMPLES
[[vk::binding(14,0)]] Texture2DMS<float,4> sceneDepth : register(t10);
float depthAt(int2 p,int lane) { return sceneDepth.Load(p,lane); }
#else
[[vk::binding(14,0)]] Texture2D<float> sceneDepth : register(t10);
float depthAt(int2 p,int lane) { return sceneDepth.Load(int3(p,0)); }
#endif
float axial(float z) {
    float d=(volume.depth.y-z*volume.depth.w)/(z*volume.depth.z-volume.depth.x);
    return d>0. && d<1e6 ? d : 1e6;
}
#endif

#ifdef LAYER
float psLayer(float4 position:SV_Position):SV_Target0 {
    int2 p=int2(position.xy);
    int2 last=int2(volume.screen.xy)-1;
    int across=int(volume.right.w);
    if(across==1) return axial(depthAt(min(p,last),0));
    bool far=((p.x+p.y)&1)!=0;
    float best=far ? 0. : 1e9;
    [loop] for(int k=0;k<4;++k) {
        float d=axial(depthAt(min(p*across+int2(k&1,k>>1)*(across-1),last),0));
        best=far ? max(best,d) : min(best,d);
    }
    return best;
}
#endif

#ifdef MARCH
#include "fog.slang"
#include "emission.slang"
#include "medium.slang"
[[vk::binding(14,0)]] Texture2D<float> layerDepth : register(t10);
[[vk::binding(15,0)]] SamplerState linearClamp : register(s3);
[[vk::binding(16,0)]] Texture3D<float4> gas : register(t11);
[[vk::binding(17,0)]] Texture3D<float4> velocity : register(t12);
[[vk::binding(18,0)]] Texture3D<float4> lightIn : register(t13);
[[vk::binding(19,0)]] Texture3D<float4> sideIn : register(t14);

// Detail below the cell size, distorted by the tracer and the velocity of the gas. In gas at rest
// only a slow drift above the base remains.
float3 folds(float3 p,float t,float4 flow,float h,float loft) {
    float3 q=float3(31.*p.x+19.*p.z,21.*p.y-17.*t,33.*p.z-22.*p.x);
    q+=float3(.75,-.42,.51)*flow.w+flow.xyz*.47;
    float3 roll=sin(q.zxy+sin(q.yzx*1.63));
    float3 tip=sin(q*2.83+.68*q.zxy+roll+.68*sin(q.yzx*3.93));
    float3 fine=sin(q.zxy*4.85-q.yzx*1.16+tip*.71);
    float amount=saturate(length(flow.xyz)*1.4);
    float3 bend=amount*(roll*.62+tip*.28+fine*.084)*min(.016/h,1.8);
    float2 rise=p.y*float2(9.4,7.3)-t*float2(5.96,4.52);
    float sway=sin(rise.x+3.1*p.z+.54*flow.w);
    float sweep=sin(rise.y-4.3*p.x+.84*sway);
    float3 billow=sin(float3(14.*p.z+rise.y,13.*p.x-11.*p.z,17.*p.x+rise.x)+roll*.54+flow.w);
    float3 drift=float3(.064*sway,0.,.057*sweep)+.022*billow;
    return bend+loft*(drift-.018*flow.xyz)/h;
}

struct Layer {
    float4 light:SV_Target0; // Light and transparency.
    float4 bend:SV_Target1;  // Offset of the picture behind by heat, in pixels.
};
Layer psMarch(float4 position:SV_Position) {
    float2 pixel=position.xy*volume.right.w;
    float2 ndc=float2(2.*pixel.x/volume.screen.x-1.,1.-2.*pixel.y/volume.screen.y);
    float3 across=volume.right.xyz*ndc.x+volume.up.xyz*ndc.y;
    bool flat=volume.eye.w>0.;
    float3 eye=volume.eye.xyz+(flat ? across : float3(0));
    float3 ray=flat ? volume.forward.xyz : volume.forward.xyz+across;
    float stretch=length(ray); // Distance along the ray for a metre of axial depth.
    ray/=stretch;
    float unit=volume.origin.w, h=volume.grid.w;
    float3 n=volume.grid.xyz, extent=n*h;
    float behind=layerDepth.Load(int3(int2(position.xy),0))*stretch/unit;
    float3 inverse=1./select(abs(ray)<1e-7,float3(1e-7),ray);
    float3 a=-eye*inverse, b=(extent-eye)*inverse;
    float3 low=min(a,b), high=max(a,b);
    float start=max(max(low.x,low.y),max(low.z,0.)), stop=min(min(high.x,high.y),min(high.z,behind));
    if(stop<=start) discard;

    VolumeLook look=volume.look;
    float t=volume.time.x, lag=volume.time.y;
    float foot=volume.anchor.w;
    float4 sum=float4(0,0,0,1);
    float weightedDepth=0., weights=0.;
    float2 bend=0.;
    float near=0., travelled=start;
    [loop] for(int i=0;i<420;++i) {
        if(travelled>=stop || sum.w<.004) break;
        float3 pos=eye+ray*travelled;
        // The light volume has half the resolution and shows where there is gas. Empty space is crossed in long steps.
        float4 lit=lightIn.SampleLevel(linearClamp,pos/extent,0);
        if(lit.w<.0012) {
            travelled+=2.2*h;
            near=0.;
            continue;
        }
        // Thin flame sheets need shorter steps than smoke.
        float ds=min(stop-travelled,h*volume.forward.w*lerp(.48,.15,near));
        pos+=ray*(ds*volume.time.w);
        float3 uvw=pos/extent;
        float4 flow=velocity.SampleLevel(linearClamp,uvw,0);
        flow.w=max(flow.w,-1.); // Solids have a marker value there.
        float3 q=pos/h, place=pos+volume.anchor.xyz;
        float loft=smoothstep(foot+.12,foot+.6,pos.y);
        float3 offset=folds(place,t,flow,h,loft);
        // Small curls follow the larger folds and are attenuated at the fuel, where the flame sheet is attached.
        float3 s=place*float3(56.,26.,67.)+float3(flow.w,-19.*t,-flow.w);
        float3 curl=sin(s.yzx+sin(s.zxy+1.1*flow.xyz)+offset*.63);
        float3 wisps=sin(s.zxy*1.83+.38*curl.yzx-.5*offset);
        float free=smoothstep(foot+.01,foot+.2,pos.y);
        offset=offset*lerp(.24,.89,free)+(.44*curl+.14*wisps)*free*min(1.,.0125/h);
        float3 donor=q+offset-flow.xyz*(lag/h);
        float4 v=gas.SampleLevel(linearClamp,donor/n,0);
        near=smoothstep(.018,.19,v.y+v.w+.6*v.x);
        float edgeHeat=smoothstep(.22,.85,v.y);
        float rich=smoothstep(.05,.4,v.x);
        v.yw*=lerp(.42,1.11,edgeHeat)*(1.-.64*rich);
        v.yw*=.7+.3*smoothstep(.01,.19,v.w+max(0.,flow.w)*.25);
        // Smoke is thinner between its folds.
        float suspended=saturate(v.z*4.);
        float erosion=smoothstep(.08,.92,.44+flow.w*.9+dot(flow.xyz,float3(.64,.13,-.53)));
        v.z*=lerp(.05,1.42,smoothstep(.015,.39,suspended))*(.21+1.23*erosion);
        // The phases include both horizontal axes. Purely vertical waves would show as stacked rings in calm flow.
        float2 lean=float2(place.x+.6*place.z,place.z-.7*place.x);
        float roll=.62*sin(11.*place.y+13.*lean.x-7.*t+3.1*flow.w+1.36*offset.x)
                  +.55*sin(17.*place.y-15.*lean.y-9.*t-2.3*flow.w+2.2*sin(6.*lean.x+2.*t)-.71*offset.z);
        v.z*=lerp(.5,1.33,smoothstep(-.6,.7,roll+.32*flow.x));
        // Fade towards the open sides, which hides the faces of the box.
        float3 side=min(q,n-q)/(n*float3(.22,.3,.22));
        side.y=n.y-q.y<q.y ? side.y : 1.;
        v*=smoothstep(0.,1.,min(side.x,min(side.y,side.z)));
        if(v.y+v.z+v.w>.001) {
            float sigma=smokeExtinction(look,v);
            float3 source=flameLight(look,v,flow.w);
            float scattering=v.z*look.core.w;
            if(scattering>0.) {
                float4 from=sideIn.SampleLevel(linearClamp,uvw,0);
                float directed=min(1.,length(from.xyz));
                float phase=1.;
                if(directed>1e-3)
                    phase+=directed*(12.566371*henyeyGreenstein(dot(ray,from.xyz)/directed,look.smoke.w)-1.);
                source+=lit.rgb*look.smoke.rgb*(scattering*phase);
            }
            float4 part=emittingSegment(source,sigma,ds);
            float w=sum.w*(1.-part.w+dot(part.rgb,float3(.2126,.7152,.0722)));
            weightedDepth+=w*travelled;
            weights+=w;
            sum=accumulateSegment(sum,part);
        }
        travelled+=ds;
    }
    [branch] if(volume.up.w>0.) {
        // Hot air bends light towards the cold side. The field is smooth, so a few steps suffice.
        float3 x=normalize(volume.right.xyz), y=normalize(volume.up.xyz);
        const int steps=10;
        float ds=(stop-start)/float(steps);
        float room=saturate((behind-stop)/max(.3,behind)+.25);
        [loop] for(int k=0;k<steps;++k) {
            float3 pos=eye+ray*(start+ds*(float(k)+volume.time.w));
            float e=1.6*h;
            float2 slope=float2(sideIn.SampleLevel(linearClamp,(pos+x*e)/extent,0).w-sideIn.SampleLevel(linearClamp,(pos-x*e)/extent,0).w,
                                sideIn.SampleLevel(linearClamp,(pos+y*e)/extent,0).w-sideIn.SampleLevel(linearClamp,(pos-y*e)/extent,0).w)/(2.*e);
            bend+=slope*ds;
        }
        bend*=volume.up.w*room;
        bend*=min(1.,24./max(1e-3,length(bend)));
    }
    Layer o;
    sum.rgb*=volume.time.z;
    [branch] if(volume.options.x>0. && weights>0.) {
#ifdef OPEN_AIR
        AirPath air=airPath(pixel,weightedDepth/weights*unit/stretch);
        sum.rgb=sum.rgb*air.left+air.light*(1.-sum.w);
#else
        float4 fog=fogIntegrated(pixel,weightedDepth/weights*unit/stretch);
        sum.rgb=sum.rgb*fog.a+fog.rgb*(1.-sum.w);
#endif
    }
    o.light=float4(min(sum.rgb,60000.),sum.w<.006 ? 0. : sum.w);
    o.bend=float4(bend.x,-bend.y,0,0);
    return o;
}
#endif

#ifdef SCENE
#ifdef FOUR_SAMPLES
[[vk::binding(14,0)]] Texture2DMS<float4,4> scene : register(t10);
float4 psBehind(float4 position:SV_Position):SV_Target0 {
    int2 p=int2(position.xy);
    return .25*(scene.Load(p,0)+scene.Load(p,1)+scene.Load(p,2)+scene.Load(p,3));
}
#else
[[vk::binding(14,0)]] Texture2D<float4> scene : register(t10);
float4 psBehind(float4 position:SV_Position):SV_Target0 { return scene.Load(int3(int2(position.xy),0)); }
#endif
#endif

#ifdef JOIN
[[vk::binding(15,0)]] SamplerState linearClamp : register(s3);
[[vk::binding(16,0)]] Texture2D<float> layerDepth : register(t11);
[[vk::binding(17,0)]] Texture2D<float4> layerLight : register(t12);
[[vk::binding(18,0)]] Texture2D<float4> layerBend : register(t13);
[[vk::binding(19,0)]] Texture2D<float4> scene : register(t14);

float4 psJoin(float4 position:SV_Position
#ifdef FOUR_SAMPLES
              ,uint lane:SV_SampleIndex
#endif
):SV_Target0 {
#ifndef FOUR_SAMPLES
    uint lane=0u;
#endif
    int2 p=int2(position.xy);
    float here=axial(depthAt(p,int(lane)));
    float across=volume.right.w;
    int2 last=int2(volume.screen.zw)-1;
    float4 light;
    float2 bend=0.;
    [branch] if(across==1. && volume.options.y==1.) {
        light=layerLight.Load(int3(p,0));
        if(volume.up.w>0.) bend=layerBend.Load(int3(p,0)).xy;
    } else {
        // Blend of the layer pixels around this one that are on the same surface as the sample. Without any, the one
        // with the closest depth is used. A full-resolution layer reads the adjacent pixels for the other samples.
        float2 at=(float2(p)+.5)/across-.5;
        int2 base=int2(floor(at));
        float2 f=at-float2(base);
        float4 blend=float4((1.-f.x)*(1.-f.y),f.x*(1.-f.y),(1.-f.x)*f.y,f.x*f.y);
        float best=1e30, total=0.;
        int2 chosen=clamp(p/int(across),0,last);
        light=0.;
        float2 sway=0.;
        [loop] for(int k=0;k<4;++k) {
            int2 tap=clamp(base+int2(k&1,k>>1),0,last);
            float apart=abs(layerDepth.Load(int3(tap,0))-here)/here;
            if(apart<best) { best=apart; chosen=tap; }
            float w=blend[k]*(apart<.04 ? 1. : 0.);
            light+=layerLight.Load(int3(tap,0))*w;
            if(volume.up.w>0.) sway+=layerBend.Load(int3(tap,0)).xy*w;
            total+=w;
        }
        if(total>.05) {
            light/=total;
            bend=sway/total;
        } else {
            [branch] if(across==1.) {
                [loop] for(int j=0;j<4;++j) {
                    int2 tap=clamp(p+int2(j==0?1:j==1?-1:0,j==2?1:j==3?-1:0),0,last);
                    float apart=abs(layerDepth.Load(int3(tap,0))-here)/here;
                    if(apart<best) { best=apart; chosen=tap; }
                }
            }
            light=layerLight.Load(int3(chosen,0));
            if(volume.up.w>0.) bend=layerBend.Load(int3(chosen,0)).xy;
        }
    }
    float3 moved=0.;
    [branch] if(volume.up.w>0. && dot(bend,bend)>.0004) {
        // Vulkan passes the position of the sample to a program that runs per sample. The copy has one value per pixel.
        float2 to=float2(p)+.5+bend;
        // The offset must not fetch a surface in front of the fire.
        if(axial(depthAt(clamp(int2(to),0,int2(volume.screen.xy)-1),0))>.9*here) {
            // A smaller camera can reuse the upper left of a larger scene copy. Clamp
            // to this camera's edge texels before normalizing by the texture extent.
            uint width,height;
            scene.GetDimensions(width,height);
            float2 extent=float2(width,height);
            if(any(extent!=volume.screen.xy)) to=clamp(to,float2(.5),volume.screen.xy-.5);
            moved=scene.SampleLevel(linearClamp,to/extent,0).rgb
                 -scene.SampleLevel(linearClamp,(float2(p)+.5)/extent,0).rgb;
        }
    }
    return float4(light.rgb+light.w*moved,1.-light.w);
}
#endif

#if defined(SPARK_VS) || defined(SPARK_PS)
struct Streak {
    float4 position:SV_Position;
    nointerpolation float4 line:TEXCOORD0;  // Both ends in scene pixels.
    nointerpolation float4 light:TEXCOORD1; // Light, and the share of the picture behind that it covers.
    nointerpolation float2 size:TEXCOORD2;  // Half width in pixels, axial metres.
};
#endif
#ifdef SPARK_VS
struct Spark { float4 place, motion, style; }; // volume-step.slang
[[vk::binding(20,0)]] StructuredBuffer<Spark> sparks : register(t15);

// Scene pixels and axial depth in box units.
float3 onPicture(float3 p) {
    float3 d=p-volume.eye.xyz;
    float3 x=volume.right.xyz, y=volume.up.xyz;
    float2 at;
    float z;
    if(volume.eye.w>0.) {
        z=dot(d,volume.forward.xyz);
        at=float2(dot(d,x),dot(d,y));
    } else {
        float3 axis=normalize(cross(x,y));
        z=dot(d,axis)/dot(volume.forward.xyz,axis);
        float3 off=d/max(z,1e-4)-volume.forward.xyz;
        at=float2(dot(off,x),dot(off,y));
    }
    at/=float2(dot(x,x),dot(y,y));
    return float3((.5+.5*float2(at.x,-at.y))*volume.screen.xy,z);
}
Streak vsSpark(uint vertex:SV_VertexID,uint instance:SV_InstanceID) {
    Streak o;
    o.position=float4(2,2,2,1);
    o.line=0.;
    o.light=0.;
    o.size=0.;
    Spark s=sparks[instance];
    if(s.place.w<0. || s.place.w>=s.motion.w || s.style.y<=0.) return o;
    float3 head=s.place.xyz-volume.anchor.xyz+s.motion.xyz*volume.time.y;
    float3 a=onPicture(head), b=onPicture(head-s.motion.xyz*volume.sparks.z);
    if(a.z<.02 || b.z<.02) return o;
    float2 way=b.xy-a.xy;
    float across=length(way);
    way=across>1e-3 ? way/across : float2(1,0);
    // At least a pixel wide. `share` is the area of the spark over that of the streak, so its light stays the same.
    float radius=s.style.y*.5*volume.screen.y/length(volume.up.xyz)/(volume.eye.w>0. ? 1. : a.z);
    float wide=max(radius,.62);
    float share=min(1.,3.14159*radius*radius/(3.14159*wide*wide+2.*wide*across));
    bool ash=s.style.z>.5;
    float left=s.place.w/s.motion.w;
    float fade=smoothstep(0.,.04,left)*smoothstep(1.,ash ? .7 : .8,left);
    float glow=s.style.x;
    float3 light=sootColour(volume.look,.35+.6*glow)*(volume.sparks.y*volume.look.edge.w*(ash ? 5. : 60.)*glow*glow);
    if(ash) light=light*glow+.09*volume.ambient.rgb;
    o.light=float4(light*(share*fade*volume.time.z),ash ? share*fade : 0.);
    o.line=float4(a.xy,b.xy);
    o.size=float2(wide,a.z*volume.origin.w);
    uint k=vertex%6u;
    float2 corner=float2(k==1u||k==4u||k==5u ? 1. : -1.,k==2u||k==3u||k==5u ? 1. : -1.);
    float2 end=corner.x>0. ? b.xy : a.xy;
    float2 pixel=end+(way*corner.x+float2(-way.y,way.x)*corner.y)*(wide+1.);
    o.position=float4(2.*pixel.x/volume.screen.x-1.,1.-2.*pixel.y/volume.screen.y,.5,1.);
    return o;
}
#endif
#ifdef SPARK_PS
#include "fog.slang"
[[vk::binding(17,0)]] Texture2D<float4> layerLight : register(t12);
float4 psSpark(Streak i):SV_Target0 {
    int2 p=int2(i.position.xy);
    if(axial(depthAt(p,0))<i.size.y) discard;
    float2 way=i.line.zw-i.line.xy, from=i.position.xy-i.line.xy;
    float d=length(from-way*saturate(dot(from,way)/max(1e-4,dot(way,way))));
    float cover=saturate(i.size.x+.5-d);
    // Half of the smoke of the layer is taken to be in front of it.
    int2 tap=min(p/int(volume.right.w),int2(volume.screen.zw)-1);
    cover*=lerp(1.,layerLight.Load(int3(tap,0)).w,.5);
    float4 light=i.light;
    [branch] if(volume.options.x>0.) {
#ifdef OPEN_AIR
        AirPath air=airPath(i.position.xy,i.size.y);
        light.rgb=light.rgb*air.left+air.light*light.w;
#else
        float4 fog=fogIntegrated(i.position.xy,i.size.y);
        light.rgb=light.rgb*fog.a+fog.rgb*light.w;
#endif
    }
    return min(light*cover,float4(6e4,6e4,6e4,1));
}
#endif
