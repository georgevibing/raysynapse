// No stock ocean variant. A movable pressure footprint displaces water in
// the same way as a moving bed. Each record is (h, hu, hv, foam).
#include "shallow.slang"
static const uint2 dimensions=uint2(256);
static const float cell=.035, dt=1./240., dry=.00025;
static const float radius=128.*cell;
float bottomAt(float2 p) {
    float2 bed=fieldBilinear(p/.14+31.5,uint2(64),3u,true).xy;
    return bed.x+bed.y*fieldInput(0).y;
}
float floorAt(float2 p,float fraction) {
    // Smooth displacement pressure swept between successive hull poses.
    float4 path=fieldInput(1);
    float2 q=(p-lerp(path.xy,path.zw,fraction))/fieldInput(0).zw;
    float pressure=fieldInput(2).x*(1.-smoothstep(.0,1.42,dot(q,q)));
    return bottomAt(p)+pressure;
}
#ifdef FIELD_STEP
float4 fieldStep(uint index,uint step,uint steps) {
    int2 c=int2(index%dimensions.x,index/dimensions.x);
    float2 p=(float2(c)+.5-128.)*cell;
    float t=fieldInput(0).x+(float(step)+1.-float(steps))*dt;
    float fraction=(float(step)+1.)/float(steps);
    float bed=floorAt(p,fraction);
    if(step==0u && fieldInput(0).x==0.) return float4(max(0.,-bed),0.,0.,0.);
    float4 state=fieldRead(index);
    float3 q=state.xyz;
    float3 flux=0.;
    [unroll] for(int side=0;side<4;++side) {
        int2 d=side==0?int2(-1,0):side==1?int2(1,0):side==2?int2(0,-1):int2(0,1);
        int2 k=c+d;
        float3 neighbor=fieldRead(fieldIndex(k,dimensions)).xyz;
        float other=floorAt(p+float2(d)*cell,fraction);
        if(any(k<0)||any(k>=int2(dimensions))) {
            neighbor=shallowWall(q,float2(d));
            other=bed;
        }
        flux+=shallowFlux(q,bed,neighbor,other,float2(d),9.81,dry);
    }
    float3 next=q-flux*(dt/cell);
    // Incoming elevation boundary in the back strip. A single surge, a
    // trough and a smaller follow-up. No looping time or precomputed phases.
    float arrival=t-.11*sin(1.8*p.x);
    float peak=arrival-.39;
    float trough=arrival-1.09;
    float pulse=arrival-2.2;
    float level=.089*exp(-7.*peak*peak)-.032*exp(-9.*trough*trough)+.061*exp(-6.*pulse*pulse);
    float entry=1.-smoothstep(-2.8,-1.7,p.y);
    next=lerp(next,float3(max(0.,level-bed),0.,level*1.35),entry*.095);
    if(next.x<dry) return float4(max(0.,next.x),0.,0.,0.);
    float2 u=shallowVelocity(next,dry);
    u*=min(1.,1.5/max(.001,length(u)))*.9994;
    next.yz=next.x*u;
    float4 advected=fieldBilinear(float2(c)-u*(dt/cell),dimensions,0u);
    float production=smoothstep(.28,.92,length(u))*(1.-smoothstep(.04,.18,next.x));
    float foam=saturate(advected.w*.994+production*.065);
    return float4(next,foam);
}
#else
#include "water-detail.slang"
float4 localState(float2 p) {
    return fieldBilinear(p/cell+127.5,dimensions,0u);
}
float fieldHeight(float2 p) {
    return floorAt(p,1.)+localState(p).x;
}
#include "heightfield.slang"
float3 sky(float3 d) {
    float3 sun=normalize(float3(.45,.48,-1.));
    float facing=saturate(dot(d,sun));
    return lerp(float3(1.8,1.68,1.37),float3(.15,.43,.72),saturate(d.y*1.4))
        +float3(1.,.8,.53)*(32.*pow(facing,480.)+.9*pow(facing,18.));
}
float3 ground(float2 p) {
    return float3(.78,.525,.266)*(.76+.09*waveFractal(48.*p)+.12*waveNoise(135.*p));
}
bool fieldShade(FieldRay ray,inout float3 radiance) {
    float2 range=fieldBox(ray,float3(-radius,-.25,-radius),float3(radius,.32,radius));
    if(range.x>=range.y) return false;
    float distanceToSurface;
    if(!fieldHeightHit(ray,range,26,6,distanceToSurface)) return false;
    float3 pos=ray.origin+distanceToSurface*ray.direction;
    float2 p=pos.xz;
    float4 fluid=localState(p);
    float h=fluid.x;
    // Keep the dry well open inside the rim. Scene depth clips the sides.
    float2 inside=(p-fieldInput(1).zw)/fieldInput(0).zw;
    inside.y/=1.-.18*clamp(inside.x,-1.,1.);
    if(dot(inside,inside)<.68 && ray.limit<1.e7) return false;
    float3 n=fieldHeightNormal(p,cell);
    float time=fieldInput(0).x;
    float footprint=distanceToSurface*frame.screen.w;
    float3 slope=waveSlopes(p,footprint,ray.direction.xz,time,fieldInput(2).yz,.38,0.,60.);
    n=normalize(n+float3(slope.x,0.,slope.y)*smoothstep(.002,.056,h));
    float3 sand=ground(p)*(.64+.36*n.y);
    float3 bounce=reflect(ray.direction,n);
    float3 through=refract(ray.direction,n,1./1.333);
    float path=h/max(.1,-through.y);
    float distance;
    float4 rear=traceScene(pos,through,path,distance);
    path=min(path,distance);
    float3 floorLight=lerp(ground(p+through.xz*path),rear.rgb,rear.w);
    float3 transmitted=mediumRadiance(floorLight,float3(.018,.28,.245),float3(16.,6.,5.),path);
    float4 front=traceScene(pos,bounce,10.,distance);
    float3 light=lerp(sky(bounce),front.rgb,front.w);
    float f=dielectricFresnel(-dot(n,ray.direction),1.333);
    float3 water=lerp(transmitted,light,f);
    float3 white=float3(1.7,1.8,1.81)*(.48+.52*n.y);
    float2 q=p-.07*shallowVelocity(fluid.xyz,dry);
    float cells=waveCells(q*29.+.68*waveFractal(7.*q));
    float foam=saturate(fluid.w*(1.31-.67*smoothstep(.04,.31,cells)+.22*waveNoise(76.*q)));
    radiance=lerp(sand,lerp(water,white,foam),smoothstep(.001,.009,h));
    return true;
}
#endif
