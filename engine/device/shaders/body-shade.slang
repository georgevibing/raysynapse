// SPDX-License-Identifier: MIT
// Soft shade behind characters. Included by lights.slang, whose buffer holds the list from word
// frame.direction.w on, 0 for none. Layout and formulas: engine/render/body-shade.hpp.
// A camera pipeline turns this off for frames without bodies, on Windows with a program of its own.
// A branch that is never taken is not enough: the code behind it still takes registers from every pixel.
#if defined(WEB) && !defined(LIGHT_POINTS)
[[vk::constant_id(13)]] const bool bodyPass = true;
#elif defined(BARE_CAMERA)
static const bool bodyPass = false;
#else
static const bool bodyPass = true;
#endif
// Light points know the list from constants of their own.
#ifdef LIGHT_POINTS
#define SHADE_LIST occlusion.layout.w
#else
#define SHADE_LIST uint(frame.direction.w)
#endif
static uint shadeBodies[2]={0u,0u}; // Bodies near this pixel.
static uint shadeRoot=0u;

// Metres from the axis a to b.
float shadeAway(float3 a,float3 b,float3 p) {
    float3 axis=b-a;
    float aa=dot(axis,axis);
    return distance(p,a+axis*(aa>1.e-8 ? saturate(dot(p-a,axis)/aa) : 0.));
}
bool gatherShade(float3 p) {
    if(!bodyPass) return false;
    uint root=SHADE_LIST;
    shadeRoot=0u;
    [branch] if(root==0u) return false;
    // A map of the ground lists the bodies in reach of each square, for any eye.
    float2 place=(p.xz-float2(asfloat(lightSet[root+4u]),asfloat(lightSet[root+11u])))*asfloat(lightSet[root+12u]);
    uint2 size=uint2(lightSet[root+2u],lightSet[root+3u]);
    if(!(all(place>=0.) && all(place<float2(size)))) return false;
    uint stride=lightSet[root+1u];
    uint area=lightSet[root+5u]+stride*(uint(place.x)+uint(place.y)*size.x);
    float reach=asfloat(lightSet[root+9u]);
    uint near=0u;
    [unroll] for(uint word=0u;word<2u;++word) {
        shadeBodies[word]=0u;
        if(word>=stride) continue;
        uint bits=lightSet[area+word];
        [loop] while(bits!=0u) {
            uint bit=uint(firstbitlow(bits));
            bits&=bits-1u;
            uint body=root+16u+16u*(32u*word+bit);
            float4 a=localRecord(body);
            if((shadeAway(a.xyz,localRecord(body+4u).xyz,p)-a.w)*reach<1.) shadeBodies[word]|=1u<<bit;
        }
        near|=shadeBodies[word];
    }
    if(near==0u) return false;
    shadeRoot=root;
    return true;
}
float shadeFade(float away,float radius) {
    float x=saturate((away-radius)*asfloat(lightSet[shadeRoot+9u]));
    return square(1.-x*x);
}
// own rises to 1 where the surface is the skin or cloth of this limb: right in front of it or inside.
float hiddenSky(float4 a,float3 b,float3 p,float3 n,inout float own) {
    float3 axis=b-a.xyz, d=a.xyz-p;
    float len=length(axis), r=a.w;
    float3 u=len>1.e-4 ? axis/len : float3(0);
    float along=dot(d,u);
    float3 near=d+u*clamp(-along,0.,len);
    float l=max(length(near),1.e-4);
    float facing=dot(n,near)/l, off=4.*l/r;
    own=max(own,max(saturate(-4.*facing)*saturate(6.-off),saturate(4.-off)));
    float ball=max(0.,facing)*min(1.,r*r/(l*l));
    if(len<=1.e-4) return ball;
    float3 across=d-along*u;
    float h=max(length(across),r), A=dot(n,across), B=dot(n,u);
    float low=along-.5*r, high=along+len+.5*r;
    if(B>1.e-4) low=max(low,-A/B);
    else if(B< -1.e-4) high=min(high,-A/B);
    else if(A<=0.) return ball;
    if(high<=low) return ball;
    float h2=h*h, ql=h2+low*low, qh=h2+high*high;
    float slab=(A*((high/qh-low/ql)+(atan(high/h)-atan(low/h))/h)/h2+B*(1./ql-1./qh))*r*h/PI;
    return saturate(max(slab,ball));
}
float hiddenLamp(float4 a,float3 b,float3 p,float3 toLight,float dist,float softness) {
    float3 axis=b-a.xyz, d=p-a.xyz;
    float aa=dot(axis,axis), al=dot(axis,toLight), den=aa-al*al;
    float s=den>1.e-6*aa ? saturate((dot(axis,d)-al*dot(toLight,d))/den) : .5;
    float t=dot(a.xyz+s*axis-p,toLight);
    s=aa>1.e-8 ? saturate(dot(d+t*toLight,axis)/aa) : 0.;
    t=dot(a.xyz+s*axis-p,toLight);
    if(t<=0. || t>=dist) return 0.;
    float away=length(d+t*toLight-s*axis), w=max(softness*t,1.e-3);
    float covered=saturate((min(away+a.w,w)-max(away-a.w,-w))/(2.*w));
    return covered*covered*(3.-2.*covered)*min(1.,t/a.w);
}
// Open share of the light from all around at a surface with this normal.
float shadeSky(float3 p,float3 n) {
    float strength=asfloat(lightSet[shadeRoot+6u]), lighter=asfloat(lightSet[shadeRoot+10u]), open=1., none=0.;
    [branch] if(strength<=0.) return 1.;
    [unroll] for(uint word=0u;word<2u;++word) {
        uint bits=shadeBodies[word];
        [loop] while(bits!=0u) {
            uint body=shadeRoot+16u+16u*(32u*word+uint(firstbitlow(bits)));
            bits&=bits-1u;
            float4 a=localRecord(body), b=localRecord(body+4u);
            float away=shadeAway(a.xyz,b.xyz,p), weight=strength*shadeFade(away,a.w), parts=1.;
            // From afar one thick capsule hides as much as all the limbs.
            float far=saturate((away-asfloat(lightSet[body+10u]))*asfloat(lightSet[body+11u]));
            [branch] if(far<1.) {
                uint end=lightSet[body+9u];
                float own=0.;
                [loop] for(uint part=lightSet[body+8u];part<end;part+=8u)
                    parts*=1.-weight*hiddenSky(localRecord(part),localRecord(part+4u).xyz,p,n,own);
                parts=lerp(parts,1.,own*lighter);
            }
            [branch] if(far>0.) parts=lerp(parts,1.-weight*hiddenSky(float4(a.xyz,b.w),b.xyz,p,n,none),far);
            open*=parts;
        }
    }
    return open;
}
// Open share of a light whose half shadow is this wide for each metre behind the body.
float shadeLamp(float3 p,float3 toLight,float dist,float softness) {
    float strength=asfloat(lightSet[shadeRoot+7u]), open=1.;
    [branch] if(strength<=0.) return 1.;
    [unroll] for(uint word=0u;word<2u;++word) {
        uint bits=shadeBodies[word];
        [loop] while(bits!=0u) {
            uint body=shadeRoot+16u+16u*(32u*word+uint(firstbitlow(bits)));
            bits&=bits-1u;
            // Most lamps miss most bodies. The capsule around all the limbs settles it.
            float4 a=localRecord(body);
            float3 b=localRecord(body+4u).xyz, axis=b-a.xyz, d=p-a.xyz;
            float aa=dot(axis,axis), al=dot(axis,toLight), den=aa-al*al;
            float3 to=(den>1.e-6*aa ? saturate((dot(axis,d)-al*dot(toLight,d))/den) : .5)*axis-d;
            float t=dot(to,toLight), more=abs(al)+a.w;
            if(t<=-more || t-more>=dist || dot(to,to)-t*t>square(a.w+softness*(t+more))) continue;
            float weight=strength*shadeFade(shadeAway(a.xyz,b,p),a.w);
            uint end=lightSet[body+9u];
            [loop] for(uint part=lightSet[body+8u];part<end;part+=8u)
                open*=1.-weight*hiddenLamp(localRecord(part),localRecord(part+4u).xyz,p,toLight,dist,softness);
        }
    }
    return open;
}
// Open share of one lamp.
float shadeLamp(float3 p,float3 toLight,float dist) {
    [branch] if(shadeRoot==0u) return 1.;
    return shadeLamp(p,toLight,dist,asfloat(lightSet[shadeRoot+8u]));
}
