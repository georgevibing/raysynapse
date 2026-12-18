// The rim, seams and residual heat belong to this stove. Keep them out of
// the generic pressure solver. Units are metres and seconds.
#define PYRO_CUSTOM_DOMAIN 1

bool domainSolid(float3 p) {
    float r=length(p.xz);
    float inner=.278+.30*(p.y-.282);
    return p.y<.247 || (p.y<.327 && r>inner);
}
float windExposure(float3 p) {
    // Tall obstacles deflect incoming air. Wind can displace the plume
    // above the bowl, but never inject fuel around the metal rim.
    return .055+.945*smoothstep(.33,.56,p.y);
}
// Spatially stagger pyrolysis along the three sticks. Charred pockets
// retain heat after the user cuts fuel. Idle ends stay cooler.
float seamFeed(float3 p,float time,float supplied,float heat) {
    float2 s=p.xz+float2(.21*p.y,.053*sin(14.*p.x));
    float patch=.5+.5*sin(37.*s.x+4.*sin(18.*s.y)+.65*sin(49.*s.y));
    float pocket=.5+.5*sin(43.*p.z+1.5*sin(64.*p.x)+.9*sin(31.*p.y));
    float radial=length(p.xz);
    float taper=1.-smoothstep(.13+.049*patch,.252,radial);
    float delay=.037+.26*smoothstep(.04,.21,radial)+.17*patch+.107*pocket;
    float ignition=smoothstep(delay,delay+.175,time);
    float seam=.56+.79*smoothstep(.11,.87,.61*patch+.39*pocket);
    float reserve=smoothstep(.66,.93,patch)*smoothstep(.28,.92,pocket);
    float residual=heat*heat*smoothstep(.46+.44*(1.-reserve),.99,heat);
    float release=max(supplied,residual*(.45+1.35*reserve));
    // The distributed seam runs dry before the tight joints do. Keep the
    // normal feed untouched, including the gradual warm-up after relight.
    if(supplied<=0.) release*=smoothstep(.59,.92,heat);
    return release*ignition*taper*seam;
}

// The diagonal billet shields a pocket at each bearing. Weight the
// exposed shoulders along the lower sticks, in stove coordinates.
float shoulder(float3 offset,float3 extent) {
    float3 q=offset/extent;
    return 1.-smoothstep(.08,1.,dot(q,q));
}
void residualSource(float3 p,float distanceToLog,float t,float feed,float heat,float dt,
                    inout float4 velocity,inout float4 gas) {
    if(feed<=0. && heat>0. && distanceToLog<.053) {
        float3 q=p*float3(43.,23.,34.);
        float pocket=.5+.5*sin(q.x+sin(2.3*q.z)+1.9*sin(q.z+q.y));
        float bed=(1.-smoothstep(.012,.053,distanceToLog))*
                  smoothstep(.262,.324,p.y)*(1.-smoothstep(.158,.24,length(p.xz)));

        // Restrict pyrolysis to a thin layer on the actual log surfaces.
        // As stored heat falls the rear joint runs out of volatiles first.
        float film=1.-smoothstep(.010,.029,distanceToLog);
        float front=shoulder(p-float3(.102,.356,.060),float3(.076,.050,.044));
        float rear=shoulder(p-float3(-.029,.360,-.078),float3(.084,.055,.050));
        float vent=.5+.5*sin(q.z+7.*t+.8*sin(q.x-11.*t));
        float joint=max(front*smoothstep(.414,.54,heat),rear*smoothstep(.57,.735,heat));
        float open=bed*pocket*smoothstep(.61+.24*(1.-pocket),.98,heat);
        // Share one diminishing source. Ease out of the supplied burn
        // without injecting a second full charge on the first cold tick.
        float charge=film*(1.-smoothstep(.92,1.,heat));
        float release=charge*max(.67*open,joint*(.82+.18*vent));
        gas.x+=dt*12.*release*(1.-gas.x);
        gas.y=max(gas.y,release*.81);

        // Cooler soot outlasts the flame. Two narrow streams displace
        // some of the diffuse smoke as the joints begin to smoulder.
        float wisp=bed*smoothstep(.45,.93,pocket)*(.64+.36*sin(q.z+7.*t))*heat;
        float trace=film*max(front,rear)*smoothstep(0.,.40,heat)*
                    (1.-smoothstep(.52,.96,heat))*(.4+.6*vent);
        gas.z+=dt*(.65*wisp+2.*trace);
        velocity.y+=dt*(2.5*wisp+4.6*trace+2.6*release);
    }
    // Cooler air is entrained from outside the rim. Quench the low
    // products there before the flow can descend onto the handles.
    float external=smoothstep(.235,.303,length(p.xz))*(1.-smoothstep(.33,.455,p.y));
    gas*=exp(-dt*78.*external);
}

#include "engine/device/shaders/pyro.slang"
