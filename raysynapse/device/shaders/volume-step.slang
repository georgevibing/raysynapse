// The solver of fire and smoke volumes, one program for each define. raysynapse/device/volume.hpp fills StepFrame. See
// docs/volumes.md.
//   VOXELS    distance to the caller's solids and the burning rate of their surface.
//   ADVECT    advects the gas, adds sources, combustion and forces.
//   DIVERGE   divergence of the velocity.
//   PRESSURE  one Jacobi sweep.
//   PROJECT   subtracts the pressure gradient from the velocity.
//   SPARKS    advects sparks and ash with the gas.
// All lengths and times are scaled to a fire in a box 0.8 m wide (Froude scaling, volume.hpp), so one set of rates
// holds for every size. Positions start at the lower corner of the box.
//   gas        x fuel, y heat, z soot, w glowing products
//   velocity   xyz at the upper faces of a cell, w a tracer that distorts the fine folds. Below -1.5: a solid.
//   pressure   x pressure, y divergence or SOLID
//   solids     x distance to the nearest solid, y burning rate of its surface here
#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
// Mesa 22.2.5 llvmpipe can read zero from a uint4 that divergent branches read too. Four scalars lie at the same offsets.
struct StepCounts {
    uint x, y, z, w;
};
#else
typealias StepCounts = uint4;
#endif
struct StepFrame {
    float4 grid;    // cells, spacing
    float4 shift;   // whole cells the box moved since the last step, time step
    float4 wind;    // wind, time
    float4 control; // phase of the noise, 1 sharp transport, strength of the rolling plume, 1 first step
    float4 gas;     // buoyancy, cooling, turbulence, dissipation rate of smoke
    float4 anchor;  // where the noise starts, share of the last pressure to start from
    StepCounts counts; // sources, solids, movers, steps of this frame
    float4 pattern; // metres a repeat covers along a solid, 1 with a picture, 1 with clean air this frame, 0
    float4 sparks;  // number, radius, life, share of ash
    float4 source[32]; // a and radius, b and fuel, velocity and heat, soot, strength, breakup, own phase
    float4 mover[48];  // a and radius, b, velocity
    float4 solid[64];  // a and radius, b and shape, turn, burn
};
[[vk::binding(0,0)]] ConstantBuffer<StepFrame> domain : register(b0);
static const float SOLID=-1000.;

#ifdef VOXELS
[[vk::binding(1,0)]] Texture2D<float4> pattern : register(t0);
[[vk::binding(2,0)]] SamplerState repeating : register(s1);
[[vk::binding(3,0)]] [format("rgba16f")] WTexture3D<float4> solidsOut : register(u0);

float3 turned(float4 q,float3 v) { // By the inverse of q.
    float3 t=2.*cross(-q.xyz,v);
    return v+q.w*t+cross(-q.xyz,t);
}
[numthreads(4,4,4)]
void voxelMain(uint3 c:SV_DispatchThreadID) {
    if(any(c>=uint3(domain.grid.xyz))) return;
    float3 p=(float3(c)+.5)*domain.grid.w;
    float nearest=1., feed=0.;
    [loop] for(uint i=0u;i<domain.counts.y;++i) {
        float4 a=domain.solid[4u*i], b=domain.solid[4u*i+1u], q=domain.solid[4u*i+2u];
        float burn=domain.solid[4u*i+3u].x;
        float d, along=0., around=0., r=max(a.w,1e-3), side;
        if(b.w>1.5) { // A box with rounded edges.
            float3 local=turned(q,p-a.xyz);
            float3 e=abs(local)-max(b.xyz-a.w,0.);
            d=length(max(e,0.))+min(max(e.x,max(e.y,e.z)),0.)-a.w;
            float3 n=abs(local)/max(b.xyz,1e-4);
            along=n.x>n.y&&n.x>n.z ? local.z : local.x;
            around=(n.y>n.x&&n.y>n.z ? local.z : local.y)/max(1e-3,6.2831853*max(b.x,max(b.y,b.z)));
            r=max(1e-3,min(b.x,min(b.y,b.z)));
            side=(p.y-a.y)/r;
        } else {
            float3 axis=b.xyz-a.xyz;
            float span=max(length(axis),1e-6);
            axis/=span;
            float3 radial=p-a.xyz;
            float t=dot(radial,axis);
            float held=clamp(t,0.,span);
            if(b.w>.5) { // Flat ends.
                float2 e=float2(length(radial-axis*t)-a.w,max(-t,t-span));
                d=min(0.,max(e.x,e.y))+length(max(e,0.));
            } else {
                d=length(radial-axis*held)-a.w;
            }
            float3 first=normalize(abs(axis.y)<.9 ? cross(axis,float3(0,1,0)) : cross(axis,float3(1,0,0)));
            float3 off=radial-axis*t;
            along=t;
            around=atan2(dot(off,cross(axis,first)),dot(off,first))*.15915494;
            side=off.y/r;
        }
        if(burn>0.) {
            float film=1.-smoothstep(.08,.61,d/min(r,.09));
            float open=.5;
            if(domain.pattern.y>0.) open=pattern.SampleLevel(repeating,float2(along/domain.pattern.x,around),0).x;
            feed=max(feed,burn*film*smoothstep(-.86,.13,side)*(.18+1.69*open));
        }
        nearest=min(nearest,d);
    }
    solidsOut.Store(c,float4(nearest,feed,0,0));
}
#endif

#ifdef ADVECT
[[vk::binding(1,0)]] Texture3D<float4> velocityIn : register(t0);
[[vk::binding(2,0)]] Texture3D<float4> gasIn : register(t1);
[[vk::binding(3,0)]] Texture3D<float4> solids : register(t2);
[[vk::binding(4,0)]] SamplerState linearClamp : register(s0);
[[vk::binding(5,0)]] [format("rgba16f")] WTexture3D<float4> velocityOut : register(u0);
[[vk::binding(6,0)]] [format("rgba16f")] WTexture3D<float4> gasOut : register(u1);

// Curl modes of a vector potential. Each wave is transverse to its wave vector, so the turbulence is divergence-free
// except for the shift of the phase by the tracer.
float3 eddies(float3 p,float t,float phase,float tracer) {
    float a=sin(dot(p,float3(23.,17.,-11.))-13.1*t+phase);
    float b=sin(dot(p,float3(-13.,31.,21.))-24.7*t-2.*phase);
    float c=sin(dot(p,float3(56.,-19.,38.))+15.3*t+1.8*tracer);
    float d=sin(dot(p,float3(39.,63.,-68.))-52.*t+phase-2.1*tracer);
    return float3(17.,-23.,0.)*(a/28.6)+float3(0.,-21.,31.)*(b/37.4)
          +float3(-19.,-56.,0.)*(c/82.)+float3(68.,0.,39.)*(d/135.);
}
// Larger, slower rolls that carry cooler smoke across several small flames.
float3 rolls(float3 p,float t,float phase,float tracer) {
    float a=12.3*p.x+2.4*sin(4.5*p.z+1.8*t+phase);
    float b=13.7*p.y-15.1*t+1.2*sin(3.1*t+phase);
    float c=16.9*p.z-1.9*sin(6.6*p.x-3.2*t);
    float d=13.1*p.y-18.7*t-.8*sin(2.6*t+phase);
    float swirl=sin(8.7*p.y-9.2*t+1.2*tracer);
    float3 rollX=float3(sin(a)*cos(b),-(.898*cos(a)*sin(b)),0.);
    float3 rollZ=float3(0.,-1.29*cos(c)*sin(d),sin(c)*cos(d));
    return rollX+.77*rollZ+.63*swirl*float3(sin(c),0.,-cos(a));
}

float4 texel(Texture3D<float4> data,int3 c) {
    return data.Load(int4(clamp(c,0,int3(domain.grid.xyz)-1),0));
}
// The gas a step ago at a place in cells. Sharp transport corrects the error of the linear interpolation on each axis
// and clamps to the eight values around it, which preserves thin flames.
float4 carriedGas(float3 back) {
    float3 n=domain.grid.xyz;
    float3 q=clamp(back,0.,n-1.);
    float4 value=gasIn.SampleLevel(linearClamp,(q+.5)/n,0);
    if(domain.control.y>0.) {
        int3 c=min(int3(q),int3(n)-2);
        float3 w=q-float3(c);
        float4 low=1e9, high=-1e9;
        [unroll] for(int k=0;k<8;++k) {
            float4 tap=gasIn.Load(int4(c+int3(k&1,(k>>1)&1,k>>2),0));
            low=min(low,tap);
            high=max(high,tap);
        }
        int3 m=clamp(int3(q+.5),1,int3(n)-2);
        float4 twice=2.*gasIn.Load(int4(m,0));
        float3 error=.5*w*(1.-w);
        float4 fixedValue=value;
        fixedValue-=error.x*(gasIn.Load(int4(m-int3(1,0,0),0))+gasIn.Load(int4(m+int3(1,0,0),0))-twice)
                   +error.y*(gasIn.Load(int4(m-int3(0,1,0),0))+gasIn.Load(int4(m+int3(0,1,0),0))-twice)
                   +error.z*(gasIn.Load(int4(m-int3(0,0,1),0))+gasIn.Load(int4(m+int3(0,0,1),0))-twice);
        // Reduced at a steep front, where the correction would clip at its peak.
        float4 weight=1.-.42*smoothstep(.11,.46,high-low);
        value=lerp(value,clamp(fixedValue,low,high),weight);
    }
    return value;
}
float capsule(float3 p,float3 a,float3 b,out float along) {
    float3 axis=b-a;
    along=saturate(dot(p-a,axis)/max(1e-8,dot(axis,axis)));
    return length(p-a-axis*along);
}
// Sources break up into separate jets, so that neighbouring roots of the flame split and merge.
void feed(float3 q,float dt,float t,float phase,float supply,float breakup,float3 speed,float3 mix,
          inout float4 v,inout float4 f) {
    float sweep=sin(18.*q.x+12.*q.z+6.7*t+phase);
    float twist=sin(59.*q.x-37.*q.z-9.3*t+1.75*sweep);
    float splits=sin(102.*q.z+41.*q.x+14.1*t+2.2*twist-phase);
    float jet=smoothstep(-.65,.91,.54*sweep+.71*twist+.59*splits);
    float source=supply*lerp(1.,.12+1.47*jet*jet,breakup);
    float amount=1.-exp(-27.*dt*source);
    f.x+=max(0.,mix.x-f.x)*amount;
    f.y=max(f.y,.64*mix.y*(1.-exp(-145.*dt*source)));
    f.z+=max(0.,mix.z-f.z)*amount;
    float share=amount*(.34+.94*jet);
    v.xyz+=share*speed-amount*.48*v.xyz*float3(.35,1.,.35);
    v.xz+=amount*breakup*float2(.23*splits,.29*twist);
    v.w=lerp(v.w,sin(117.*q.x-92.*q.z+16.*t+1.6*sweep),amount);
}

[numthreads(4,4,4)]
void advectMain(uint3 c:SV_DispatchThreadID) {
    if(any(c>=uint3(domain.grid.xyz))) return;
    float h=domain.grid.w, dt=domain.shift.w, t=domain.wind.w, phase=domain.control.x;
    float3 p=(float3(c)+.5)*h, q=p+domain.anchor.xyz;
    float4 wall=solids.Load(int4(c,0));
    if(wall.x<=0.) {
        velocityOut.Store(c,float4(0,0,0,-2));
        gasOut.Store(c,0.);
        return;
    }
    float roll=domain.control.z;
    float3 wind=domain.wind.xyz;
    float4 v=float4(wind,0.), f=0.;
    [branch] if(domain.control.w==0.) {
        int3 old=int3(c)+int3(domain.shift.xyz);
        float3 motion=texel(velocityIn,old).xyz;
        // The velocity lies on the faces. Interpolate it to the centre and trace the path back in two steps.
        float3 incoming=float3(texel(velocityIn,old-int3(1,0,0)).x,texel(velocityIn,old-int3(0,1,0)).y,
                               texel(velocityIn,old-int3(0,0,1)).z);
        motion=.5*(motion+incoming);
        float3 mid=float3(old)-motion*(.5*dt/h);
        motion=velocityIn.SampleLevel(linearClamp,(mid+.5)/domain.grid.xyz,0).xyz;
        float3 back=float3(old)-motion*(dt/h);
        v=velocityIn.SampleLevel(linearClamp,(back+.5)/domain.grid.xyz,0);
        f=carriedGas(back);
        // Gas that enters from outside is clean air.
        if(any(back<-.5)||any(back>domain.grid.xyz-.5)) {
            f=0.;
            v=float4(wind,0.);
        }
    }
    [loop] for(uint i=0u;i<domain.counts.x;++i) {
        float4 a=domain.source[4u*i], b=domain.source[4u*i+1u], s=domain.source[4u*i+2u], e=domain.source[4u*i+3u];
        float unused;
        float weight=1.-smoothstep(.45,1.,capsule(p,a.xyz,b.xyz,unused)/a.w);
        if(weight*e.y>0.) feed(q,dt,t,phase+e.w,weight*e.y,e.z,s.xyz,float3(b.w,s.w,e.x),v,f);
    }
    if(wall.y>0.) {
        // The burning rate varies over the surface and over time, 0.56 to 1.31 of the given strength.
        float pulse=.5+.5*sin(71.*q.x+47.*q.y-53.*q.z+7.7*t+phase);
        feed(q,dt,t,phase,wall.y*(.56+.75*pulse),1.,float3(0,.7,0),float3(1,1,0),v,f);
    }

    // Rich gas burns slowly. New soot glows after the reaction, and cold soot remains as smoke.
    float react=smoothstep(.12,.42,f.y)*(1.-.67*f.x);
    float spent=f.x*(1.-exp(-dt*22.*react));
    f.x=(f.x-spent)*exp(-dt*.9);
    f.y=min(1.3,(f.y+1.34*spent)*exp(-dt*3.34*domain.gas.y));
    f.z=min(1.,(f.z+spent*(.19+.52*f.x))*exp(-dt*.89*domain.gas.w));
    f.w=min(1.25,(f.w+1.53*spent)*exp(-dt*5.2));

    float activity=saturate(1.26*f.y+.8*f.z);
    float3 stirring=(7.*activity)*eddies(q,t,phase,v.w);
    float drift=5.2;
    if(roll>0.) {
        float plume=smoothstep(.015,.39,f.z+.42*f.y);
        stirring+=(4.7*roll*plume)*rolls(q,t,phase,v.w);
        float cold=roll*smoothstep(.025,.16,f.z)*(1.-smoothstep(.08,.38,f.y));
        float a=6.9*q.y-5.3*t+phase+sin(7.*q.x-2.*t);
        float b=10.4*q.z+1.3*sin(5.2*q.y+2.2*t);
        stirring+=cold*float3(2.86*sin(a),-.92*cos(b),2.71*cos(a+.83*sin(b)));
        drift-=3.4*min(roll,1.)*plume;
    }
    v.xyz+=dt*(float3(0.,domain.gas.x*(10.8*f.y-.37*f.z),0.)+domain.gas.z*stirring);
    v.xyz*=exp(-dt*.94);
    v.xz=lerp(v.xz,wind.xz,1.-exp(-dt*drift));
    v.w*=exp(-dt*.67);

    // Moving bodies push the gas and remove the gas inside them.
    [loop] for(uint k=0u;k<domain.counts.z;++k) {
        float4 a=domain.mover[3u*k];
        float3 b=domain.mover[3u*k+1u].xyz, go=domain.mover[3u*k+2u].xyz;
        float unused;
        // Includes the positions half a step and a whole step ago, because a fast body could skip cells.
        float d=min(capsule(p,a.xyz,b,unused),min(capsule(p+go*(.5*dt),a.xyz,b,unused),capsule(p+go*dt,a.xyz,b,unused)));
        float inside=1.-smoothstep(a.w-.5*h,a.w+1.5*h,d);
        if(inside>0.) {
            v.xyz=lerp(v.xyz,go,inside);
            v.w=lerp(v.w,sin(61.*q.y+43.*q.x),.2*inside);
            f*=1.-.85*inside*inside;
        }
    }
    // Remove the gas near the open sides, which prevents its return when the wind turns.
    float3 edge=min(float3(c),domain.grid.xyz-1.-float3(c));
    f*=smoothstep(0.,4.,min(edge.x,min(edge.z,domain.grid.y-1.-float(c.y))));
    gasOut.Store(c,f);
    velocityOut.Store(c,v);
}
#endif

#ifdef SPARKS
// Positions are relative to the origin of the noise, so sparks stay in place when the box moves.
struct Spark {
    float4 place;  // place, age. Below zero it is inactive.
    float4 motion; // velocity, life
    float4 style;  // heat, radius, 1 for ash, its own random number
};
[[vk::binding(1,0)]] Texture3D<float4> velocityIn : register(t0);
[[vk::binding(2,0)]] Texture3D<float4> gasIn : register(t1);
[[vk::binding(3,0)]] Texture3D<float4> solids : register(t2);
[[vk::binding(4,0)]] SamplerState linearClamp : register(s0);
[[vk::binding(5,0)]] RWStructuredBuffer<Spark> sparks : register(u2);

uint mixed(uint h) {
    h=(h^(h>>16))*0x7feb352du;
    h=(h^(h>>15))*0x846ca68bu;
    return h^(h>>16);
}
float random(inout uint h) {
    h=mixed(h+0x9e3779b9u);
    return float(h>>8)/16777216.;
}
// A place on a burning surface: one source or solid picked by its strength.
bool ignite(inout uint h,out float3 p,out float3 v) {
    float total=0.;
    [loop] for(uint i=0u;i<domain.counts.x;++i) total+=domain.source[4u*i+3u].y*domain.source[4u*i+1u].w;
    [loop] for(uint k=0u;k<domain.counts.y;++k) total+=domain.solid[4u*k+3u].x;
    p=0.;
    v=0.;
    if(random(h)>=total) return false;
    float pick=random(h)*total;
    float3 r=2.*float3(random(h),random(h),random(h))-1.;
    float along=random(h), up=random(h);
    [loop] for(uint a=0u;a<domain.counts.x;++a) {
        float share=domain.source[4u*a+3u].y*domain.source[4u*a+1u].w;
        if(pick<share) {
            float4 from=domain.source[4u*a];
            p=lerp(from.xyz,domain.source[4u*a+1u].xyz,along)+.6*from.w*r;
            v=domain.source[4u*a+2u].xyz+float3(.6*r.x,.9+2.2*up*up,.6*r.z);
            return true;
        }
        pick-=share;
    }
    [loop] for(uint b=0u;b<domain.counts.y;++b) {
        float share=domain.solid[4u*b+3u].x;
        if(pick<share) {
            float4 from=domain.solid[4u*b], to=domain.solid[4u*b+1u];
            if(to.w>1.5) p=from.xyz+float3(r.x*to.x,to.y+domain.grid.w,r.z*to.z);
            else p=lerp(from.xyz,to.xyz,.06+.88*along)+from.w*float3(.4*r.x,1.1,.4*r.z);
            v=float3(.5*r.x,1.1+2.4*up*up,.5*r.z);
            return true;
        }
        pick-=share;
    }
    return false;
}
[numthreads(64,1,1)]
void sparkMain(uint3 id:SV_DispatchThreadID) {
    uint i=id.x;
    if(i>=uint(domain.sparks.x)) return;
    float3 extent=domain.grid.xyz*domain.grid.w;
    float dt=domain.shift.w*float(domain.counts.w), t=domain.wind.w;
    Spark s=sparks[i];
    uint h=mixed(i*7919u+uint(s.style.w*16777216.));
    if(domain.pattern.z>0.) {
        h=mixed(i*7919u+uint(abs(domain.control.x)*1048576.));
        s.place=float4(0,0,0,-domain.sparks.z*random(h));
        s.motion=0.;
        s.style=float4(0,0,0,random(h));
    }
    float3 p=s.place.xyz-domain.anchor.xyz, v=s.motion.xyz;
    float age=s.place.w+dt;
    if(s.place.w<0.) {
        if(age>=0.) {
            if(ignite(h,p,v) && solids.SampleLevel(linearClamp,p/extent,0).x>0.) {
                bool ash=random(h)<domain.sparks.w;
                float size=random(h), last=random(h);
                s.motion.w=domain.sparks.z*(ash ? 1.1+1.4*last : .35+.9*last);
                s.style=float4(ash ? .55 : 1.,domain.sparks.y*(ash ? 1.6+2.*size : .5+.8*size),ash ? 1. : 0.,random(h));
                age=0.;
            } else {
                age=-.12*(1.+random(h));
                s.style.w=random(h);
            }
        }
    } else if(age>=s.motion.w) {
        age=-.5*domain.sparks.z*random(h);
        s.style.w=random(h);
    } else {
        bool ash=s.style.z>.5;
        float3 uvw=p/extent, air=domain.wind.xyz;
        float heat=0.;
        bool within=all(uvw>0.) && all(uvw<1.);
        if(within) {
            air=velocityIn.SampleLevel(linearClamp,uvw,0).xyz;
            heat=min(1.,gasIn.SampleLevel(linearClamp,uvw,0).y);
        }
        float own=s.style.w, drag=ash ? 12.+6.*own : 3.6+2.7*own;
        float3 push=float3(0,ash ? 3.5*heat-.7 : 7.*heat-2.6,0);
        push.xz+=(ash ? 3.6 : 1.7)*float2(sin(9.*own+(5.+6.*own)*t),cos(17.*own+(7.-3.*own)*t));
        float keep=exp(-dt*drag);
        v=air+(v-air)*keep+push*((1.-keep)/drag);
        p+=dt*v;
        uvw=p/extent;
        if(within && all(uvw>0.) && all(uvw<1.)) {
            float d=solids.SampleLevel(linearClamp,uvw,0).x;
            if(d<.5*domain.grid.w) { // Pushed out of the solid, with part of its speed.
                float3 step=domain.grid.xyz;
                float3 n=float3(solids.SampleLevel(linearClamp,uvw+float3(1./step.x,0,0),0).x-solids.SampleLevel(linearClamp,uvw-float3(1./step.x,0,0),0).x,
                                solids.SampleLevel(linearClamp,uvw+float3(0,1./step.y,0),0).x-solids.SampleLevel(linearClamp,uvw-float3(0,1./step.y,0),0).x,
                                solids.SampleLevel(linearClamp,uvw+float3(0,0,1./step.z),0).x-solids.SampleLevel(linearClamp,uvw-float3(0,0,1./step.z),0).x);
                n=n/max(1e-6,length(n));
                p+=n*(.5*domain.grid.w-d);
                v-=1.3*min(0.,dot(v,n))*n;
            }
        }
        s.style.x*=exp(-dt*(ash ? .75 : 1.5));
    }
    s.place=float4(p+domain.anchor.xyz,age);
    s.motion.xyz=v;
    sparks[i]=s;
}
#endif

#ifdef DIVERGE
[[vk::binding(1,0)]] Texture3D<float4> velocityIn : register(t0);
[[vk::binding(2,0)]] Texture3D<float4> gasIn : register(t1);
[[vk::binding(3,0)]] Texture3D<float4> pressureIn : register(t2);
[[vk::binding(4,0)]] [format("rg32f")] WTexture3D<float2> pressureOut : register(u0);

[numthreads(4,4,4)]
void divergeMain(uint3 id:SV_DispatchThreadID) {
    int3 c=int3(id), n=int3(domain.grid.xyz);
    if(any(c>=n)) return;
    float4 v=velocityIn.Load(int4(c,0));
    if(v.w<-1.5) {
        pressureOut.Store(id,float2(0.,SOLID));
        return;
    }
    float3 flux=v.xyz;
    if(c.x+1<n.x && velocityIn.Load(int4(c+int3(1,0,0),0)).w<-1.5) flux.x=0.;
    if(c.y+1<n.y && velocityIn.Load(int4(c+int3(0,1,0),0)).w<-1.5) flux.y=0.;
    if(c.z+1<n.z && velocityIn.Load(int4(c+int3(0,0,1),0)).w<-1.5) flux.z=0.;
    // Every side but the floor is open. The outflow has the speed of the gas near it.
    float3 incoming=float3(flux.x,max(0.,domain.wind.y),flux.z);
    if(c.x>0) incoming.x=velocityIn.Load(int4(c-int3(1,0,0),0)).x;
    if(c.y>0) incoming.y=velocityIn.Load(int4(c-int3(0,1,0),0)).y;
    if(c.z>0) incoming.z=velocityIn.Load(int4(c-int3(0,0,1),0)).z;
    float4 f=gasIn.Load(int4(c,0));
    float expansion=domain.grid.w*5.2*f.x*smoothstep(.14,.72,f.y);
    float start=0.;
    if(domain.anchor.w>0. && domain.control.w==0.) {
        int3 old=clamp(c+int3(domain.shift.xyz),0,n-1);
        start=domain.anchor.w*pressureIn.Load(int4(old,0)).x;
    }
    pressureOut.Store(id,float2(start,dot(flux-incoming,float3(1.))-expansion));
}
#endif

#if defined(PRESSURE) || defined(PROJECT)
[[vk::binding(1,0)]] Texture3D<float4> pressureIn : register(t0);
float2 pressureAt(int3 c) { return pressureIn.Load(int4(c,0)).xy; }
#endif
#ifdef PRESSURE
[[vk::binding(2,0)]] [format("rg32f")] WTexture3D<float2> pressureOut : register(u0);
float neighbour(int3 c,float centre) {
    float2 p=pressureAt(c);
    return p.y==SOLID ? centre : p.x;
}
[numthreads(4,4,4)]
void pressureMain(uint3 id:SV_DispatchThreadID) {
    int3 c=int3(id), n=int3(domain.grid.xyz);
    if(any(c>=n)) return;
    float2 p=pressureAt(c);
    if(p.y!=SOLID) {
        // Zero pressure outside. The floor of the box is closed.
        float s=0.;
        if(c.x>0) s+=neighbour(c-int3(1,0,0),p.x);
        if(c.y>0) s+=neighbour(c-int3(0,1,0),p.x); else s+=p.x;
        if(c.z>0) s+=neighbour(c-int3(0,0,1),p.x);
        if(c.x+1<n.x) s+=neighbour(c+int3(1,0,0),p.x);
        if(c.y+1<n.y) s+=neighbour(c+int3(0,1,0),p.x);
        if(c.z+1<n.z) s+=neighbour(c+int3(0,0,1),p.x);
        p.x=(s-p.y)/6.;
    }
    pressureOut.Store(id,p);
}
#endif

#ifdef PROJECT
[[vk::binding(2,0)]] Texture3D<float4> velocityIn : register(t1);
[[vk::binding(3,0)]] [format("rgba16f")] WTexture3D<float4> velocityOut : register(u0);
float face(int3 c,float v,float p) {
    float2 next=pressureAt(c);
    return next.y==SOLID ? 0. : v+p-next.x;
}
[numthreads(4,4,4)]
void projectMain(uint3 id:SV_DispatchThreadID) {
    int3 c=int3(id), n=int3(domain.grid.xyz);
    if(any(c>=n)) return;
    float2 p=pressureAt(c);
    float4 v=velocityIn.Load(int4(c,0));
    if(p.y!=SOLID) {
        if(c.x+1<n.x) v.x=face(c+int3(1,0,0),v.x,p.x); else v.x+=p.x;
        if(c.y+1<n.y) v.y=face(c+int3(0,1,0),v.y,p.x); else v.y+=p.x;
        if(c.z+1<n.z) v.z=face(c+int3(0,0,1),v.z,p.x); else v.z+=p.x;
        v.xyz*=min(1.,4./max(.001,length(v.xyz)));
    } else {
        v=0.;
    }
    velocityOut.Store(id,v);
}
#endif
