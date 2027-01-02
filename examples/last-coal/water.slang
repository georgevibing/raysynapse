#include <raysynapse/device/shaders/dielectric.slang>

static const float level = -.008;
[[vk::binding(13,0)]] Texture2DMS<float4,4> mirrorImage : register(t13);

// A worn hollow drains into the long channel between the front courses.
// The stones supporting the feet keep their original elevations.
Vertex basin(Vertex v) {
    if (v.look.w>=8.) {
        float2 p=v.pos.xz;
        float2 q=p-float2(.295,.618);
        float2 local=float2(dot(q,float2(.89,-.456)),dot(q,float2(.456,.89)));
        float shore=length(local/float2(.406,.55))+.109*sin(22.*p.x+18.*p.y)+.075*sin(37.*p.y-9.*p.x);
        float2 end=p-float2(.61,1.204);
        float inlet=length(end/float2(.33,.51))+.115*sin(37.*p.x-19.*p.y)+.08*cos(28.*p.x+12.*p.y);
        shore=min(shore,inlet);
        float depth=.0138*(1.-smoothstep(.51,1.06,shore))*smoothstep(.336,.487,length(p));
        v.pos.y-=depth*smoothstep(-.02,-.007,v.pos.y);
    }
    return v;
}

Pixel wetVS(Vertex v) { return meshVS(basin(v)); }

Pixel mirrorVS(Vertex v) {
    v=basin(v);
    float3 world=v.pos;
    v.pos=reflectPoint(world,float3(0.,1.,0.),level);
    Pixel s=meshVS(v);
    s.pos=world;
    s.look.w+=16.;
    return s;
}

// Differentiated capillary wave packets, with area spreading and damping.
float2 ringSlope(float2 q, float age, float speed) {
    float r=length(q);
    float a=age*speed;
    float x=r-a*.249;
    float envelope=exp(-x*x*1640.-a*2.7)*smoothstep(0.,.07,a);
    float pulse=sin(x*335.)+.48*sin(x*238.+.38);
    return q/max(.003,r)*(.031*pulse*envelope*rsqrt(1.+r*22.));
}

float3 filmNormal(float2 p, float depth) {
    float time=camera.sim.control.x;
    float u=.87*p.x-.494*p.y;
    float v=.494*p.x+.87*p.y;
    float2 slope=float2(.0021,.00085)*sin(59.*u+22.*v-3.1*time+.32*sin(22.*v));
    slope+=float2(-.00051,.00131)*sin(92.*v-34.*u+4.4*time);
    slope+=float2(.00067,.00034)*sin(167.*u+69.*v-7.5*time);
    slope*=1.84+min(1.3,abs(camera.sim.control.z))*1.15;
    slope+=ringSlope(p-float2(.431,1.163),frac((time-2.37)*.216)*4.6296,.87);
    slope+=ringSlope(p-float2(.628,1.322),frac((time-4.52)*.196)*5.102,1.034);
    slope+=ringSlope(p-float2(.277,.649),frac((time-.67)*.187)*5.3476,1.);
    slope+=ringSlope(p-float2(.522,.937),frac((time+.37)*.251)*3.9841,.91);
    slope+=ringSlope(p-float2(.372,.888),frac((time-2.33)*.136)*7.3529,1.17);
    slope*=smoothstep(0.,.003,depth);
    return normalize(float3(slope.x,1.,slope.y));
}

// Evaluate a single reflected ray. Hardware depth chooses the actual blocker.
// Count covered MSAA samples separately, so a partially covered rivet cannot
// turn into a wall across the whole pixel. Distances are in camera z.
float3 reflectedRadiance(float3 p,float3 direction,float2 uv,float planeDepth) {
    float2 pixel=clamp(uv*camera.outputSize.xy-.5,0.,camera.outputSize.xy-1.001);
    int2 at=int2(floor(pixel));
    float2 f=frac(pixel);
    float3 color=0.;
    float z=0., coverage=0.;
    [unroll] for(int j=0;j<4;++j) {
        int2 off=int2(j%2,j/2);
        float2 w=lerp(1.-f,f,float2(off));
        float weight=w.x*w.y*.25;
        [unroll] for(int k=0;k<4;++k) {
            float4 value=mirrorImage.Load(at+off,k);
            if(value.w>0.) {
                color+=weight*value.rgb;
                coverage+=weight;
                z+=weight*value.w;
            }
        }
    }
    float horizon=1.-smoothstep(.0,.52,direction.y);
    float3 skyColor=sky(direction)+(.128+.11*horizon)*skylobe(direction);
    float rayZ=max(.02,dot(direction,camera.forward.xyz*float3(1.,-1.,1.)));
    float limit=coverage>.0001 ? max(0.,(z/coverage-planeDepth)/rayZ) : 6.;
    bool scatter=camera.right.w>0.;
    float4 flame=integrateFire(camera.sim,plume,flow,regions,p,direction,limit,.5,camera.settings.z,scatter);
    float3 light=flame.rgb*coverage+flame.w*color;
    if(coverage<.99999) {
        if(coverage>.0001)
            flame=integrateFire(camera.sim,plume,flow,regions,p,direction,6.,.5,camera.settings.z,scatter);
        light+=(1.-coverage)*(flame.rgb+skyColor*flame.w);
    }
    return light;
}

float2 projectVector(float3 d) {
    float2 q=float2(dot(camera.right.xyz,d),-dot(camera.up.xyz,d));
    q.x/=camera.outputSize.z;
    return .5+.5*q/(camera.outputSize.w*max(.001,dot(camera.forward.xyz,d)));
}

float3 coat(float3 d,float distance,float3 bottom) {
    float eyeHeight=camera.eye.y-level;
    if(eyeHeight<=0.||d.y>=-.0005||distance>=12.)return bottom;
    float t=-eyeHeight/d.y;
    float depth=(distance-t)*(-d.y);
    if(depth<=0.)return bottom;
    float3 p=camera.eye.xyz+d*t;
    // Same aerial perspective as the supporting stones. The thin mortar
    // seams farther away must fade into the background at the same rate.
    float air=1.-smoothstep(.87,2.9,length(p.xz));
    if(air<=0.)return bottom;
    float grains=grain(p.xz*154.);
    float edge=depth+.0011*(grains-.5);
    float3 n=filmNormal(p.xz,edge);
    float3 r=reflect(d,n);
    float eta=1./1.333;
    float F=dielectricReflectance(-dot(d,n),eta);
    float planeDepth=t*dot(d,camera.forward.xyz);
    float3 v=r*float3(1.,-1.,1.);
    // Parallax on a disturbed surface vanishes where it touches a solid.
    float path=clamp(length(p.xz),.18,2.);
    float2 mirrorUV=projectVector(t*d+v*path);
    float3 reflected=reflectedRadiance(p,r,mirrorUV,planeDepth);
    float3 into=refract(d,n,eta);
    float segment=depth/max(.35,-into.y);
    float3 bed=bottom;
    float2 hit=projectVector(d*t+into*segment);
    if(all(hit>0.)&&all(hit<1.)) {
        int2 sampleAt=int2(hit*camera.outputSize.xy);
        float3 transmitted=0.;
        [unroll] for(int k=0;k<4;k++){
            float4 c=surfaces.Load(sampleAt,k);
            float h=c.w-planeDepth;
            transmitted+=h>0.&&h<.06 ? c.rgb : bottom;
        }
        bed=lerp(bottom,transmitted*.25,.74);
    }
    float3 attenuation=exp(-segment*float3(14.,11.,9.));
    float3 under=bed*attenuation+float3(.009,.011,.013)*(1.-attenuation);
    float cover=smoothstep(-.00018,.00224,edge)*air;
    // The shallow fringes are broken by individual stone grains.
    float shallow=1.-smoothstep(.0006,.0048,edge);
    cover*=1.-.52*shallow*smoothstep(.49,.74,grains);
    // Keep a narrow, broken band of surface tension along the shallows.
    float lip=(1.-smoothstep(.0006,.0023,depth))*smoothstep(.00008,.00042,depth);
    F=lerp(F,1.,lip*smoothstep(.47,.79,grains)*.15);
    return lerp(bottom,lerp(under,reflected,F),cover);
}
