#include "pyro-render.slang"

struct Shot {
    FlameGrid sim;
    float4 eye, right, up, forward, outputSize, settings;
};
[[vk::binding(0,0)]] ConstantBuffer<Shot> camera : register(b0);
[[vk::binding(1,0)]] StructuredBuffer<float4> flow : register(t1);
[[vk::binding(2,0)]] StructuredBuffer<float4> plume : register(t2);
[[vk::binding(7,0)]] Texture2DMS<float4,4> surfaces : register(t7);

[[vk::binding(10,0)]] StructuredBuffer<float4> regions : register(t10);

// Two calibrated planes per scan. Explicit gradients keep anisotropic
// footprints continuous at material boundaries and across the UV seam.
[[vk::binding(11,0)]] Texture2DArray<float4> scans : register(t11);
[[vk::binding(12,0)]] SamplerState tile : register(s12);

struct Vertex {
    float3 pos:POSITION;
    float3 normal:NORMAL;
    float2 uv:TEXCOORD0;
    float4 look:COLOR0;
};

struct Pixel {
    float4 clip:SV_Position;
    float3 pos:TEXCOORD0;
    float3 normal:TEXCOORD1;
    float2 uv:TEXCOORD2;
    float4 look:TEXCOORD3;
};

Pixel meshVS(Vertex v) {
    Pixel p;
    float3 eye=v.pos-camera.eye.xyz;
    float z=dot(eye,camera.forward.xyz);
    float x=dot(eye,camera.right.xyz)/camera.outputSize.z;
    float y=dot(eye,camera.up.xyz);
    p.clip=float4(float2(x,y)/camera.outputSize.w, z*1.0002-.012,z);
    p.pos=v.pos;
    p.normal=v.normal;
    p.uv=v.uv;
    p.look=v.look;
    return p;
}

float hash(float2 p) {
    float3 q=frac(p.xyx*float3(.1031,.103,.0973));
    q+=dot(q,q.yzx+33.33);
    return frac((q.x+q.y)*q.z);
}
float noise(float2 p) {
    float2 i=floor(p),f=frac(p);
    f=f*f*(3.-2.*f);
    return lerp(lerp(hash(i),hash(i+float2(1,0)),f.x),
                lerp(hash(i+float2(0,1)),hash(i+1.),f.x),f.y);
}
float grain(float2 p) {
    return noise(p)*.54+noise(p*2.081)*.26+noise(p*4.338)*.14+noise(p*9.49)*.06;
}
float3 sky(float3 d) {
    float horizon=exp(-abs(d.y)*6.);
    float horizonGlow=.5+.5*dot(d,normalize(float3(-.5,.1,-1.)));
    float3 haze=lerp(float3(.0006,.002,.004),float3(.010,.022,.038),horizon*horizonGlow);
    return haze*(.5+.5*saturate(dot(d,normalize(float3(-.6,.6,-1.)))+.3));
}

// Visibility against the same finite log segments used for gas boundaries.
// Restrict the shadow ray to the segment between light and receiver.
float visibility(float3 pos,float3 l) {
    float v=1.;
    [unroll] for (int i=0;i<3;i++) {
        float4 a=camera.sim.logs[2*i];
        float3 w=pos-a.xyz;
        float3 e=camera.sim.logs[2*i+1].xyz-a.xyz;
        float aa=dot(l,l), bb=dot(l,e), cc=dot(e,e);
        float s=saturate((aa*dot(e,w)-bb*dot(w,l))/max(1.e-7,aa*cc-bb*bb));
        float t=clamp(dot(e*s-w,l)/max(.0001,aa),.04,1.);
        float d=length(w+t*l-e*s);
        v*=smoothstep(a.w*.65,a.w*1.20+t*.04,d);
    }
    return v;
}

float energy(float volume) {
    // Artistic exposure for the incandescent volume, with soft compression
    // of brief flare-ups. Keep the centroid free to move within its region.
    return .221*(1.-exp(-610.*volume));
}

// Trace the reflected ray through the same density, temperature and
// velocity as the primary ray. The turned iron profile is a coarse
// occluder. Its curvature and the two beads are visible in shallow water.
float3 skylobe(float3 d) {
    // Broad overcast opening behind the smoke, reflected at grazing angles.
    float band=exp(-6.*abs(d.y-.36));
    float lobe=pow(saturate(dot(d,normalize(float3(-.69,.61,-1.)))),12.);
    return float3(.17,.295,.46)*(.34+band*.75+lobe*1.71);
}

float3 puddle(float3 p,float3 d,float heat,bool lit,bool standing) {
    // The directional sky highlight is already in the surface lighting.
    float3 environment=sky(d)+.47*skylobe(d);
    if(!lit || d.y<=0.001) return environment;
    float2 step=d.xz/d.y;
    float2 rim=p.xz+(.322-p.y)*step;
    float rimDistance=length(rim);
    float r=length(p.xz+(.212-p.y)*step);
    float shade=min(r-.256,rimDistance-.311);
    float visible=smoothstep(-.006,.002,shade);
    float edge=exp(-430.*abs(shade));
    float brass=exp(-590.*abs(length(p.xz+(.30-p.y)*step)-.303));
    float3 metal=float3(.024,.033,.048)+heat*float3(.39,.098,.009)*(.24+brass+edge);
    if(visible<=0.) return metal;
    // The thin film retains the broad flame highlight from the light
    // regions. Reserve the volume trace for the level water surface.
    if(!standing) return lerp(metal,environment,visible);
    float4 flame=integrateFire(camera.sim,plume,flow,regions,p,d,3.,.5,heat,camera.right.w>0.);
    return lerp(metal,environment*flame.w+flame.rgb,visible);
}

#include "water.slang"

float4 shadeMesh(Pixel s,bool coated) {
    bool mirrored=coated && s.look.w>15.;
    if(mirrored)s.look.w-=16.;
    float3 p=s.pos;
    float3 eye=camera.eye.xyz-p;
    if(mirrored)eye=reflectPoint(camera.eye.xyz,float3(0.,1.,0.),level)-p;
    float3 v=normalize(eye);
    float3 n=normalize(s.normal);
    int m=int(s.look.w+.5);
    float3 base=s.look.rgb;
    float2 uv=s.uv;
    float2 q=(m>=8?p.xz:uv)+p.y*float2(.35,.67);
    float fine=grain(q*465.);
    float mid=grain(q*72.);
    float rough=.64;
    float metal=0.;
    float3 glow=0.;
    // Sample transported heat just above the carbon. The moving gas controls
    // short changes at a fracture, the fuel reserve controls its slow cooling.
    float gasHeat=0.;
    float relief=.00034;
    float bump=mid+.24*fine;
    float r=length(p.xz);
    float fireOn=(camera.settings.y==1. || camera.settings.y==4.)?0.:1.;
    bool hearth=grainBurn(camera.sim);
    bool wood=m>=2 && m<8;
    if(wood && fireOn>0.) {
        float3 probe=p+n*.016+float3(0.,.011,0.);
        float3 qGas=(probe-camera.sim.origin.xyz)/camera.sim.grid.w-.5;
        float4 gas=sampleField(plume,qGas,int3(camera.sim.grid.xyz));
        gasHeat=smoothstep(.12,.89,gas.y+.35*gas.w);
    }
    float2 mapUV=wood ? uv/1.2 : p.xz/.9;
    // The full-size scans give the large pits and bark ridges. A second
    // sample supplies broken fibres and grains below the mesh scale.
    float2 microUV=mapUV*(wood ? float2(3.43,2.1) : float2(3.71,3.71))+.38;
    float layer=wood ? 2. : 0.;
    float4 albedo=scans.Sample(tile,float3(mapUV,layer));
    float4 surface=scans.Sample(tile,float3(mapUV,layer+1.));
    float4 detail=scans.Sample(tile,float3(microUV,layer+1.));
    float3 colour=pow(albedo.rgb,2.2);
    float2 slopes=surface.rg*2.-1.+(detail.rg-.5)*.84;
    float blend=0.;
    float wet=0.,film=0.,crest=0.;
    if(m<2) {
        metal=1.;
        rough=(m==1?.26:.39)+.29*(fine-.5);
        base*=.5+mid+fine*.13;
    } else if (m>=8) {
        float saturation=grain(p.xz*3.47)+.42*(mid-.5)+(.61-surface.b)*.54;
        float tide=1.-smoothstep(-.007,.003,p.y+(.003*mid-.001));
        wet=max(tide,smoothstep(.36,.79,saturation));
        rough=lerp(albedo.a,.135,wet);
        base*=clamp(colour/float3(.294,.284,.248),.12,2.5);
        base*=surface.a*(.46+.33*mid+.25*fine)*(1.-wet*.56);
        relief=.00021;
        blend=m==10 ? .84 : lerp(.65,.24,wet);
        if(m==10) { rough=max(rough,.44); base*=.34; }
        // The plane in Shop::pavement lies 8 mm below the supports.
        // A capillary film climbs higher in pits than on raised grains.
        crest=smoothstep(.55,.78,.70*surface.b+.30*detail.b);
        film=1.-smoothstep(0.,.0022,(p.y+.008)*(1.+1.45*crest));
        // Break a level reflection where exposed aggregate emerges.
        // Leave submerged joints dark enough to see through the sky.
        if(hearth) {
            float silt=grain(p.xz*12.+.31*mid)+.27*(detail.b-.5);
            film*=.40+.60*smoothstep(.22,.74,silt+.39*(.53-surface.b));
        }
        if(coated)film=0.;
        rough=lerp(rough,.058,film);
        relief=lerp(relief,.000013,film);
        blend*=1.-film;
        base=lerp(base,float3(.007,.009,.012)*(.41+.85*mid),film);
    } else {
        float line=grain(uv*float2(415.,23.)+float2(mid*2.,0));
        if(m==4) line=.5+.25*sin(length(uv+float2(.002,-.003))*1570.+mid*7.+grain(uv*28.)*12.);
        bump+=line;
        rough=(m==5||m==7)?.91:.76;
        base*=.50+.32*mid+.39*line+.30*fine;
        float carbon=clamp(dot(colour,float3(1.,4.,.7))/.82,.14,2.);
        float crevice=saturate((.616-surface.b)*7.);
        float texture=carbon*surface.a*detail.a;
        float amount=m==4?.21:m==3?.56:.91;
        blend=m==4?.28:m==3?.81:1.55;
        base*=lerp(1.,texture*1.08,amount);
        rough=clamp(rough+.8*(albedo.a-.62)+.08*crevice,.36,.95);
        if(m==6) {
            // The mesh reserves a whole quad when ANY corner is hot.
            // Emit only from its interpolated recess. At the shared lip
            // the maximum stored value on a cold neighbour is .23 + .016.
            float recess=smoothstep(.247,.56,s.look.x);
            float fibre=grain(uv*float2(602.,103.)+float2(mid*2.7,fine));
            float split=.5*(line+fibre)+.6*(mid-.5)+.37*(detail.b-.5);
            float pore=smoothstep(.26,.64,split);
            float t=camera.sim.control.x;
            float pulse=.5+.5*sin(mid*6.+uv.y*76.+2.7*t+.94*sin(uv.x*33.+t*4.9));
            float h=saturate(s.look.x+.36*(mid-.5)+.21*crevice+.23*(detail.a-.95)
                +.27*(pulse-.5)+.19*gasHeat);
            float3 color=lerp(float3(1.,.017,.001),float3(1.,.32,.018),h*h);
            glow=color*(h*h)*recess*(.18+2.25*pore)*(.56+.76*fine)*(.02+.98*camera.settings.z);
            base=float3(.024,.014,.011)*(.48+line+.43*fine);
            bump-=.18*recess*pore;
        }
    }
    // The grooves in the carbonized surface are strongest above the
    // exposed coals. Keep the end grain visible in mixed light.
    if(m==5 || m==6) {
        float2 cell=uv*float2(128.,46.)+float2(mid*2.,fine*.24);
        float fissure=1.-smoothstep(.028,.12,min(abs(frac(cell.x)-.5),abs(frac(cell.y)-.5)));
        float ember=smoothstep(.35,.76,mid+.34*(fine-.5));
        float rising=saturate(camera.sim.control.x*.12);
        float carbon=saturate(.6+(.25-r)*2.+.2*rising);
        if(m==6) glow*=.29+1.56*ember;
        else {
            base*=1.-.44*fissure*carbon;
            bump-=.4*fissure*carbon;
            glow+=float3(1.,.092,.002)*(.2+.8*camera.settings.z)
                *fissure*carbon*ember*max(0.,1.-r*4.3);
        }
    }
    if(hearth && wood && m!=7) {
        float3 fibre=nearestFibre(p,camera.sim.logs[0],camera.sim.logs[1],camera.sim.logs[2],
                                  camera.sim.logs[3],camera.sim.logs[4],camera.sim.logs[5]);
        float2 vents=ventPattern(fibre.xy);
        float pocket=1.-smoothstep(.081,.236,r);
        float reserve=pocket*camera.settings.z;
        float exposed=reserve*(.18+.82*gasHeat)*(.18+.82*vents.x);
        float plate=1.-smoothstep(.012,.205,vents.y+.36*(mid-.5)+.35*(fine-.5));
        float hot=plate*exposed*smoothstep(.34,.83,.41*detail.b+.59*fine+.62*(mid-.5));
        float ash=smoothstep(.53,.83,.44*mid+.32*fine+.24*surface.b)*(1.-plate);
        // Pale insulating crust on cooler ridges. Recesses respond to
        // changes in the heat field above the same fibre.
        base*=1.-.59*reserve;
        base+=float3(.136,.117,.103)*ash*reserve*(1.-gasHeat);
        bump+=reserve*(.24*ash-.65*plate);
        glow+=float3(1.,.044+.117*gasHeat,.005)*hot*2.15;
        if(m==5 && p.y<.30) {
            float core=smoothstep(.41,.70,mid+.34*(fine-.5));
            glow+=float3(1.,.058,.001)*reserve*core*(.14+.92*plate);
        }
    }
    // Surface gradient from world position and a height in metres.
    float3 dpdx=ddx(p), dpdy=ddy(p);
    float3 rx=cross(dpdy,n), ry=cross(n,dpdx);
    float det=dot(dpdx,rx);
    float3 slope=sign(det)*(ddx(bump)*rx+ddy(bump)*ry);
    n=normalize(n-relief*slope/max(1.e-9,abs(det)));
    // Cotangent frame from the metric UV chart. DX maps store +V down.
    float2 du=ddx(mapUV),dv=ddy(mapUV);
    float3 tangent=sign(det)*(rx*du.x+ry*dv.x);
    float3 bitangent=sign(det)*(rx*du.y+ry*dv.y);
    float scale=rsqrt(max(1.e-19,max(dot(tangent,tangent),dot(bitangent,bitangent))));
    n=normalize(n+blend*scale*(tangent*slopes.x+bitangent*slopes.y));
    if(m==9) {
        float t=camera.sim.control.x;
        float2 ripple=sin(p.xz*float2(93.,61.)+p.zx*31.+t*2.7+mid);
        // A drop spreads out from a fixed impact point while amplitude
        // decays. The normal varies in space, the water level stays fixed.
        float2 offset=p.xz-float2(.492,1.093);
        float radius=length(offset);
        float age=frac(t*.23)*4.3478;
        float phase=radius-age*.28;
        float drop=.039*exp(-phase*phase*480.-age*2.1)*sin(phase*395.)*smoothstep(.0,.06,age);
        float2 wave=drop*offset/max(radius,.001)+ripple*(.005+abs(camera.sim.control.z)*.007);
        n=normalize(n+float3(wave.x,0.,wave.y));
    } else if(m>=8 && film>0.) {
        n=normalize(lerp(n,float3(0.,1.,0.),film));
    }
    float3 reflection=reflect(-v,n);
    float ndv=saturate(dot(v,n));
    float3 f0=lerp(float3(.042),base,metal);
    float3 fresnel=f0+(1.-f0)*pow(1.-ndv,5.);
    if(m==5||m==7) fresnel*=.38;
    // The stone beneath the dielectric is in water, not in air. Do not
    // reflect the sky and flame a second time at the submerged interface.
    float submerged=coated && m>=8 ? 1.-smoothstep(level-.0006,level+.0009,p.y) : 0.;
    fresnel*=1.-.994*submerged;
    float contact=lerp(.18,1.,smoothstep(.18,.48,r)+saturate(p.y*2.)*(1.-smoothstep(.18,.48,r)));
    if (m>=8) contact*=.14+.86*smoothstep(.022,.069,length(float2(max(abs(p.x),abs(p.z))-.30,min(abs(p.x),abs(p.z)))));
    float3 ambient=base*float3(.10,.146,.235)*(.32+.68*saturate(n.y));
    float3 rgb=contact*(ambient+sky(reflection)*fresnel*(1.-.75*rough));
    float3 skyLight=normalize(float3(-.65,.36,-1.));
    float shine=pow(saturate(dot(reflection,skyLight)),lerp(150.,6.,rough));
    rgb+=contact*float3(.46,.69,1.05)*(fresnel*shine+base*.38*saturate(dot(n,skyLight)));
    float reflectedFlame=0.,pool=0.,irradiance=0.;
    [loop] for (int i=0;i<6;i++) {
        if(fireOn==0.) break;
        float4 region=regions[i];
        float power=energy(region.w);
        float3 coalPos=float3((float(i%3)-1.)*.108,.303,(i<3?-.069:.069));
        float3 source=lerp(coalPos,region.xyz,saturate(power*175.));
        float3 separation=coalPos-p;
        float residual=.006*(.21+.79*camera.settings.z)/(.016+dot(separation,separation));
        float3 emberLight=float3(1.,.139,.021)*residual;
        float coalDiffuse=saturate(dot(normalize(separation),n));
        rgb+=fireOn*emberLight*(base*.95+fresnel*.14)*(.18+.82*coalDiffuse);
        if(power<.00001) continue;
        float3 d=source-p;
        float d2=dot(d,d);
        float3 l=normalize(d);
        float vis=visibility(p+n*.005,d);
        // Project each bright region past the iron rim to the stone.
        // Its angular width determines how quickly the shadow softens.
        if (p.y<.10) {
            float t=(.322-p.y)/max(.001,d.y);
            float rim=length(p.xz+d.xz*t);
            float penumbra=.018+.072*t;
            vis*=.025+.975*smoothstep(.303-penumbra,.303+penumbra,rim);
        }
        float3 flux=float3(1.,.251,.048)*power/(.018+d2);
        // Broad illumination scattered back into the open seams of the
        // split wood. Use the same six moving centroids for the nearby iron.
        irradiance+=flux.x*(.12+.88*vis)*saturate(.64+.55*dot(l,n));
        float skyward=smoothstep(.24,.57,source.y);
        float distanceXZ=length(d.xz);
        float reach=exp(-2.41*distanceXZ);
        pool+=power*reach*(.15+.85*skyward);
        float specLobe=pow(saturate(dot(l,reflection)),lerp(73.,12.,rough));
        reflectedFlame+=power*specLobe*(.18+.82*vis)/(.05+d2);
        if(m<2) {
            float hotSide=saturate(dot(normalize(p.xz+float2(.0001,0.)),source.xz*4.));
            float lightWrap=.021+.41*hotSide;
            rgb+=fireOn*flux*(.21+.79*vis)*lightWrap*(.022+fresnel)*smoothstep(.085,.29,p.y);
        }
        float3 h=normalize(v+l);
        float a2=rough*rough*rough*rough+.0035;
        float ndh=saturate(dot(h,n));
        float denom=1.+ndh*ndh*(a2-1.);
        float spec=a2/(denom*denom+.00001);
        float ndl=saturate(dot(n,l));
        rgb+=fireOn*flux*(.062+.938*vis)*ndl*(base*(1.-metal*.9)+fresnel*.42*spec);
    }
    if(m>=8) {
        wet=saturate(wet+.16*(mid-.5));
        float feet=length(float2(max(abs(p.x),abs(p.z))-.30,min(abs(p.x),abs(p.z))));
        float occlusion=smoothstep(.207,.47,r)*smoothstep(.017,.07,feet);
        float3 bounce=float3(1.,.25,.04)*fireOn;
        float finish=lerp(m==10?.045:1.,.12,film)*(1.-.96*submerged);
        rgb+=bounce*occlusion*finish*(pool*(.093+.29*mid)+reflectedFlame*(.06+wet*.56));
        if(film>0.) {
            float reflectance=.0204+.9796*pow(1.-ndv,5.);
            float3 mirror=puddle(p,reflection,camera.settings.z,fireOn>0.,m==9);
            // The dark bed keeps the same mapped fissures as the banks.
            float3 bottom=clamp(colour,.03,.87)*float3(.040,.049,.057)
                *surface.a*detail.a*(.55+.90*mid);
            reflectance*=1.-.62*crest;
            if(hearth) {
                float sediment=.38+.62*surface.a;
                mirror*=float3(.78,.68,.59)*sediment;
                bottom+=base*float3(.21,.14,.08)*(.28+mid)*detail.a;
            }
            rgb=lerp(rgb,lerp(bottom,mirror,reflectance)+rgb*.205,film);
        }
    }
    if (m<2) {
        if(coated) {
            // Grazing light from the cool opening catches the turned edges,
            // including the underside seen only in the water.
            float3 softbox=skylobe(reflection);
            float rim=pow(saturate(1.-ndv),2.);
            rgb+=softbox*(.026+.52*rim)*(.26+.74*mid)*(.26+.74*saturate(1.+reflection.y));
        }
        float patina=pow(1.-ndv,2.);
        rgb+=fireOn*camera.settings.z*float3(.048,.012,.0012)*(patina*.5+saturate(n.y)*.19)*(.26+mid)*(.21+.79*smoothstep(.04,.31,p.y));
    }
    if(m>=2 && m<=7) {
        float bounce=1.-exp(-.31*irradiance);
        float heated=fireOn*camera.settings.z;
        glow*=.32+1.16*bounce+.79*gasHeat;
        float3 reflectedHeat=float3(1.,.24,.043)*(bounce*.68+gasHeat*.84);
        rgb+=fireOn*reflectedHeat*(base+.016*fine)*(.45+.93*mid);
        float crack=smoothstep(.68,.89,mid+.21*(fine-.5));
        float3 coalLight=float3(1.,.139,.011);
        if(m==5) {
            float streak=grain(uv*float2(239.,42.)+mid*3.1);
            float hotCrack=crack*pow(streak,3.)*(1.-smoothstep(.09,.24,r));
            rgb+=heated*coalLight*(1.5*hotCrack+base*.046);
        }
        if(p.y<.28 && m==5)rgb+=coalLight*heated*(.002+.16*crack+.006*fine);
    }
    float haze=smoothstep(.87,2.9,r);
    rgb=lerp(rgb+glow*fireOn,sky(-v),haze);
    if(mirrored && p.y<level)discard;
    if(mirrored)eye.y=-eye.y;
    return float4(rgb,dot(-eye,camera.forward.xyz));
}

float4 meshPS(Pixel s):SV_Target0 { return shadeMesh(s,false); }
float4 wetPS(Pixel s):SV_Target0 { return shadeMesh(s,true); }

float4 screenVS(uint id:SV_VertexID):SV_Position {
    return float4(id==1 ? 3. : -1.,id==2 ? 3. : -1.,0.,1.);
}

float3 display(float3 x) {
    x=max(0.,x*camera.settings.x);
    float3 film=(x*(2.51*x+.03))/(x*(2.43*x+.59)+.14);
    return pow(saturate(film),1./2.2);
}

// The transported heat lowers the local index. Central differences in
// the two perspective projection directions give a coherent displacement
// even at grazing angles. Fixed midpoints avoid a noisy per-pixel phase.
float2 refractGas(float3 d,float2 xy,float dz,float2 hit,float surface) {
    float h=camera.sim.grid.w;
    int3 dim=int3(camera.sim.grid.xyz);
    float3 dx=camera.right.xyz-xy.x*camera.forward.xyz;
    float3 dy=xy.y*camera.forward.xyz-camera.up.xyz;
    float ds=(hit.y-hit.x)/16.;
    float2 angle=0.;
    [loop] for(int i=0;i<16;++i) {
        float t=hit.x+(float(i)+.5)*ds;
        float3 q=(camera.eye.xyz+d*t-camera.sim.origin.xyz)/h-.5;
        float3 edge=min(q,camera.sim.grid.xyz-1.-q);
        float taper=smoothstep(0.,4.,min(edge.x,min(edge.y,edge.z)));
        float2 heatDiff=float2(sampleField(plume,q+dx,dim).y-sampleField(plume,q-dx,dim).y,
                               sampleField(plume,q+dy,dim).y-sampleField(plume,q-dy,dim).y);
        // Artistic log-index contrast. Gas temperature is normalized.
        float2 gradient=heatDiff*(-.0016*taper/(2.*h*dz));
        angle+=refractiveStep(gradient,t,surface,ds);
    }
    float2 pixels=angle*(.5*camera.outputSize.y/camera.outputSize.w);
    // A continuous one-pixel limit keeps the bilinear footprint adjacent
    // to the source. It cannot jump over a thin foreground occluder.
    return pixels*rsqrt(1.+dot(pixels,pixels));
}

// Approximate the refractivity of dry air at constant pressure.
// The solver stores normalized heat. This conversion is a display model,
// not a measured gas temperature. Compute differences without subtracting
// near-one indices in single precision.
float airIndex(float3 q,int3 dim) {
    float heat=max(0.,sampleField(plume,q,dim).y);
    float ratio=4.5*heat;
    return -.00027*ratio/(1.+ratio);
}

float2 traceGas(float3 d,float2 xy,float dz,float2 hit,float surface) {
    float h=camera.sim.grid.w;
    int3 dim=int3(camera.sim.grid.xyz);
    float ds=(hit.y-hit.x)/24.;
    RefractedRay ray;
    ray.position=camera.eye.xyz+d*hit.x;
    ray.direction=d;
    [loop] for(int i=0;i<24;++i) {
        float3 q=(ray.position+ray.direction*(.5*ds)-camera.sim.origin.xyz)/h-.5;
        float3 edge=min(q,camera.sim.grid.xyz-1.-q);
        float taper=smoothstep(0.,3.,min(edge.x,min(edge.y,edge.z)));
        float3 dx=float3(.5,0.,0.);
        float3 gradient=float3(airIndex(q+dx,dim)-airIndex(q-dx,dim),
                               airIndex(q+dx.zxy,dim)-airIndex(q-dx.zxy,dim),
                               airIndex(q+dx.yzx,dim)-airIndex(q-dx.yzx,dim));
        ray=advanceRay(ray,gradient*(taper/h),ds);
    }
    float3 end=ray.position-camera.eye.xyz;
    float depth=surface*dz;
    float z=dot(ray.direction,camera.forward.xyz);
    if(z<=.001) return 0.;
    end+=ray.direction*((depth-dot(end,camera.forward.xyz))/z);
    float2 delta=float2(dot(end,camera.right.xyz),dot(end,camera.up.xyz))/depth-xy;
    float2 pixels=delta*float2(1.,-1.)*(.5*camera.outputSize.y/camera.outputSize.w);
    return pixels*rsqrt(1.+dot(pixels,pixels));
}

float3 guardedRefraction(int2 pixel,float2 shift,float z,float3 base) {
    int2 origin=pixel+int2(floor(shift));
    float2 f=frac(shift);
    float3 result=base;
    [unroll] for(int j=0;j<4;++j) {
        int2 ij=int2(j%2,j/2);
        int2 tap=origin+ij;
        if(all(tap>=0) && all(tap<int2(camera.outputSize.xy)) && any(tap!=pixel)) {
            float2 weight=lerp(1.-f,f,float2(ij));
            float3 color=0.;
            float confidence=1.;
            [unroll] for(int k=0;k<4;++k) {
                float4 sample=surfaces.Load(tap,k);
                confidence=min(confidence,refractionWeight(z,sample.w,.022));
                color+=sample.xyz*.25;
            }
            result+=(color-base)*(weight.x*weight.y*confidence);
        }
    }
    return result;
}

float4 compositePS(float4 pos:SV_Position):SV_Target0 {
    int2 pixel=int2(pos.xy);
    float2 xy=(pos.xy/camera.outputSize.xy*2.-1.)*float2(camera.outputSize.z,-1.)*camera.outputSize.w;
    float3 d=normalize(camera.forward.xyz+xy.x*camera.right.xyz+xy.y*camera.up.xyz);
    float dz=dot(camera.forward.xyz,d);
    if(camera.settings.y==5.) {
        // A purely absorbing filter over an emitting slab on the left,
        // and a solid blocker between them on the right.
        float4 front=emittingSegment(float3(0.),2.,.25);
        float4 back=emittingSegment(float3(.8,.4,.1),0.,.5);
        if(xy.x>=0.) back=accumulateSegment(float4(.04,.09,.16,0.),back);
        float4 combined=accumulateSegment(front,back);
        return float4(combined.rgb+.2*combined.w,1.);
    }
    if (camera.settings.y==2.) {
        float4 sample=emittingSegment(float3(.8,.4,.1),xy.x<0.?0.:2.,.5);
        return float4(sample.rgb+float3(.2,.2,.2)*sample.w,1.);
    }
    float3 base=0.;
    float farT=0.,nearT=1000.;
    [unroll] for(int i=0;i<4;i++) {
        float4 c=surfaces.Load(pixel,i);
        float t=c.w>0.?c.w/dz:50.;
        base+=c.w>0.?c.rgb:sky(d);
        nearT=min(nearT,t);
        farT=max(farT,t);
    }
    float phase=.35+.3*hash(float2(pixel));
    if(grainBurn(camera.sim))
        phase=.41+.18*hash(float2(pixel));
    float3 rgb=base*.25;
    // Use the physical focus plane at the brazier. Far stone samples are
    // gathered only from the same background to avoid halos around iron.
    float coc=smoothstep(.32,1.85,nearT*dz-camera.eye.w);
    if(coc>0. && nearT<10. && camera.settings.y!=3.) {
        float3 blur=0.;
        float weight=0.;
        [unroll] for(int j=0;j<16;++j){
            float angle=2.399963*float(j);
            float2 o=float2(cos(angle),sin(angle))*(sqrt(float(j)+.5)*coc*2.7);
            int2 ij=clamp(pixel+int2(round(o)),int2(0),int2(camera.outputSize.xy)-1);
            float4 sample=surfaces.Load(ij,j%4);
            float w=sample.w>nearT*dz-.28?1.:0.;
            blur+=w*sample.xyz;
            weight+=w;
        }
        rgb=lerp(rgb,blur/max(weight,1.),coc*saturate(weight*.25));
    }
    float waterT=51.;
    float3 wetLayer=rgb;
#ifndef COAL_BASELINE
    if(camera.forward.w>0. && d.y<-.0005 && camera.eye.y>level) {
        waterT=(level-camera.eye.y)/d.y;
        if(farT>waterT && farT<12.){
            float covered=0., total=0.;
            float3 bed=0.;
            [unroll] for(int k=0;k<4;++k) {
                float4 sample=surfaces.Load(pixel,k);
                float t=sample.w/dz;
                if(t>waterT){
                    covered+=1.;
                    bed+=sample.rgb;
                    total+=t;
                }
            }
            if(covered>0.) {
                bed/=covered;
                wetLayer=coat(d,total/covered,bed);
                rgb+=(wetLayer-bed)*(.25*covered);
            }
        }
    }
#endif
    if(camera.settings.y!=1. && camera.settings.y!=4.) {
#ifdef COAL_BASELINE
        const bool scatter=false, bend=false;
#else
        bool scatter=camera.right.w>0., bend=camera.up.w>0.;
#endif
        float4 medium=integrateFire(camera.sim,plume,flow,regions,camera.eye.xyz,d,nearT,phase,camera.settings.z,scatter);
        // Refract the scene behind rising gas. Sample a coarse thermal
        // gradient, and never pull foreground detail over an opaque edge.
        float2 hit=fieldInterval(camera.eye.xyz,d,camera.sim,nearT);
        if(bend) {
            if(hit.y>hit.x && nearT<50. && farT-nearT<.01) {
                bool curved=grainBurn(camera.sim);
                float2 shift=curved ? traceGas(d,xy,dz,hit,nearT) : refractGas(d,xy,dz,hit,nearT);
                if(curved) shift*=1.-coc;
                float confidence=1.-smoothstep(.004,.01,farT-nearT);
                rgb=guardedRefraction(pixel,shift*confidence,nearT*dz,rgb);
            }
        } else if(hit.y>hit.x && camera.settings.y==0. && farT-nearT<.012) {
            float3 q=(camera.eye.xyz+d*lerp(hit.x,hit.y,.49)-camera.sim.origin.xyz)/camera.sim.grid.w-.5;
            int3 dim=int3(camera.sim.grid.xyz);
            float center=sampleField(plume,q,dim).y;
            float2 gradient=float2(sampleField(plume,q+camera.right.xyz,dim).y-center,
                                   center-sampleField(plume,q+camera.up.xyz,dim).y);
            float2 deflect=clamp(gradient*13.,-2.5,2.5);
            int2 nearby=clamp(pixel+int2(round(deflect)),int2(0),int2(camera.outputSize.xy)-1);
            float4 refracted=surfaces.Load(nearby,0);
            if(abs(refracted.w-nearT*dz)<.03 && refracted.w>0.)
                rgb=lerp(rgb,refracted.rgb,saturate(length(deflect))*.57);
        }
        rgb=medium.rgb+rgb*medium.w;
        if(farT>nearT+.01 && nearT<2.5) {
            // Repair edge pixels where foreground iron covers only some samples.
            rgb=0.;
            [loop] for(int k=0;k<4;k++) {
                float4 c=surfaces.Load(pixel,k);
                float t=c.w>0.?c.w/dz:50.;
                float4 layer=medium;
                if(t>nearT+.01) layer=integrateFire(camera.sim,plume,flow,regions,camera.eye.xyz,d,t,phase,camera.settings.z,scatter);
                float3 layerColor=t>waterT && farT<12. ? wetLayer : (c.w>0.?c.rgb:sky(d));
                rgb+=.25*(layer.rgb+layer.w*layerColor);
            }
        }
    }
    if(camera.settings.y==0.) {
        // Weak forward scattering near the fire. Use the actual emitting
        // samples and occlude the glow with the front of the bowl.
        float3 toLight=float3(0.,.475,0.)-camera.eye.xyz;
        float t=dot(d,toLight);
        float3 offAxis=toLight-t*d;
        float emitted=0.;
        [unroll]for(int j=0;j<6;j++)emitted+=energy(regions[j].w);
        float falloff=exp(-14.*dot(offAxis,offAxis))*smoothstep(t-.46,t,nearT)*step(0.,t);
        // Keep a dark interval between separated flames. A broad veil
        // over the contact points otherwise erases the coolest fibres.
        if(grainBurn(camera.sim)) falloff*=.54;
        rgb+=float3(1.,.245,.04)*emitted*falloff*.18;
    }
    return float4(display(rgb),1.);
}


// The transparent draw uses the same opaque samples as the volume.
struct Mote {
    float4 positionAge, velocityLife, priorSize, style;
};
[[vk::binding(8,0)]] StructuredBuffer<Mote> motes : register(t8);
[[vk::binding(9,0)]] StructuredBuffer<uint2> drawOrder : register(t9);
struct MotePixel {
    float4 clip:SV_Position;
    float2 quad:TEXCOORD0;
    float4 state:TEXCOORD1;
    float2 shape:TEXCOORD2;
};

MotePixel moteVS(uint vertex:SV_VertexID,uint instance:SV_InstanceID) {
    Mote m=motes[drawOrder[instance].y];
    float3 pos=m.positionAge.xyz;
    float3 fromEye=pos-camera.eye.xyz;
    float z=dot(fromEye,camera.forward.xyz);
    float2 screen=float2(dot(fromEye,camera.right.xyz),dot(fromEye,camera.up.xyz));
    float3 delta=pos-m.priorSize.xyz;
    float2 tangent=float2(dot(delta,camera.right.xyz),dot(delta,camera.up.xyz));
    float trail=length(tangent);
    float ash=m.style.z;
    tangent/=max(trail,.000001);
    if(ash>.5 || trail<.000001) tangent=float2(cos(m.style.y),sin(m.style.y));
    float2 corner=float2(vertex==1||vertex==2||vertex==4?1.:-1., vertex==2||vertex==4||vertex==5?1.:-1.);
    float pixelWidth=2.*camera.outputSize.w/camera.outputSize.y*z;
    float w=max(.62*pixelWidth,m.priorSize.w);
    float streak=ash>.5?.34*w:min(.0055,trail*.095);
    float halo=ash>.5?1.6:4.7;
    screen+=tangent*(corner.x*(streak+w*halo)-streak)
        +float2(-tangent.y,tangent.x)*corner.y*w*halo;
    screen.x/=camera.outputSize.z;
    MotePixel p;
    p.clip=float4(screen/camera.outputSize.w,z*1.0002-.012,z);
    if(m.positionAge.w<0. || camera.settings.y==1. || camera.settings.y==2. || camera.settings.y==5.)p.clip=float4(2.,2.,2.,1.);
    p.quad=corner*float2(streak/w+halo,halo);
    p.state=float4(z,m.style.x,m.style.y,ash);
    p.shape=float2(streak/w,saturate((m.velocityLife.w-m.positionAge.w)*6.));
    return p;
}

float4 motePS(MotePixel p):SV_Target0 {
    float coverage=0.;
    [unroll] for(int i=0;i<4;i++) {
        float z=surfaces.Load(int2(p.clip.xy),i).w;
        coverage+=z<=0.?.25:.25*saturate((z-p.state.x)/.009);
    }
    float2 q=float2(max(0.,abs(p.quad.x)-p.shape.x),p.quad.y);
    float heat=saturate(p.state.y);
    float opacity=coverage*p.shape.y;
    if(p.state.w>.5) {
        q.y/=max(.16,abs(sin(p.state.z*1.77)));
        float edge=length(q)+.13*sin(5.*p.quad.x+p.state.z)+.21*abs(p.quad.x+p.quad.y);
        float a=(1.-smoothstep(.37,1.,edge))*opacity*.81;
        float3 ash=lerp(float3(.075,.067,.053),float3(1.,.32,.031),heat*heat);
        if(grainBurn(camera.sim)) {
            float facing=.5+.5*sin(p.state.z*1.77);
            float glint=smoothstep(.40,.98,q.x+.42*q.y+.3*facing);
            ash=lerp(float3(.14,.126,.112),ash,heat)
               +float3(.39,.245,.113)*facing*(.21+glint);
            a*=.44+.56*facing;
        }
        return float4(a*ash,a);
    }
    float d=dot(q,q);
    float core=exp(-2.2*d);
    float glow=exp(-.25*d)*.22;
    float3 color=lerp(float3(.9,.075,.002),float3(1.,.74,.22),heat*heat);
    return float4(color*opacity*heat*(core+glow),core*heat*opacity);
}
