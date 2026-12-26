// What stands in the sky of Quality::openSky behind the air: sun, moon, stars, milky way and the glow of the air at
// night. Every function gives light at the three wavelengths of open-sky.slang, not exposed, as it reaches the eye.
// Textures come as parameters, because the picture binds them in another place than the tables do. Nothing here comes
// from a file: the marks of the moon are drawn from the places of its seas, stars and milky way are generated.
#ifndef OPEN_SKY_NIGHT
#define OPEN_SKY_NIGHT
#include "open-sky.slang"

float nightNoise(float3 p) { // -1 to 1, smooth.
    float3 i=floor(p), f=p-i, u=f*f*f*(f*(f*6.-15.)+10.);
    float sum=0.;
    [loop] for(int n=0;n<8;++n) {
        float3 c=float3(n&1,(n>>1)&1,n>>2);
        uint3 q=uint3(int3(i+c))*uint3(1597334673u,3812015801u,2798796415u);
        uint k=(q.x^q.y^q.z)*1597334673u; k^=k>>16;
        float3 g=float3(k&0x3ffu,(k>>10)&0x3ffu,(k>>20)&0x3ffu)/511.5-1.;
        float3 w=lerp(1.-u,u,c);
        sum+=w.x*w.y*w.z*dot(g,f-c);
    }
    return 1.4*sum;
}
float nightClouds(float3 p,int octaves) {
    float sum=0., a=.5;
    [loop] for(int i=0;i<octaves;++i) { sum+=a*nightNoise(p); p=p.yzx*2.03+19.7; a*=.5; }
    return sum;
}

// The air bends light. How far something is lifted that is seen at this height, in radians. After Bennett.
float skyLift(float y) {
    float seen=max(-1.,asin(clamp(y,-1.,1.))*180./SKY_PI);
    return 2.909e-4*min(1.5,sky.molecules.g/.0123)/max(.02,tan((seen+7.31/(seen+4.4))*SKY_PI/180.));
}
// Place on the disc of a body, in its radii: x to the right, y up, as it would be without the air. Near the horizon
// its lower edge is lifted more than its upper one, so it looks flat. z: distance from its middle.
float3 discPlace(float3 d,float3 body,float radius) {
    float3 side=normalize(cross(body,float3(0,1,0))+float3(1e-6,0,0)), over=cross(side,body), away=d-body;
    float2 p=float2(dot(away,side),dot(away,over)-(skyLift(d.y)-skyLift(body.y)))/radius;
    return float3(p,dot(d,body)>0. ? length(p) : 1e6);
}
// Share of a pixel that the disc covers. It never gets smaller than a pixel. It gets fainter instead, so it does not
// flicker.
float discCover(float place,float radius,float pixel) { return saturate(.5+(1.-place)*radius/pixel); }
float aboveGround(float3 d,float h,float pixel) { return saturate(.5+(d.y-skyHorizon(h))/pixel); }

// `pixel`: size of a pixel in radians.
float3 sunDisc(Texture2D<float4> through,SamplerState smooth,float3 d,float h,float pixel) {
    float radius=max(sky.sun.w,.75*pixel), wide=1.6*radius+2.*pixel;
    float3 away=d-sky.sun.xyz;
    [branch] if(dot(away,away)>wide*wide) return 0;
    float3 at=discPlace(d,sky.sun.xyz,radius);
    float cover=discCover(at.z,radius,pixel);
    if(cover<=0.) return 0;
    // Its edge is darker than its middle, and redder.
    static const float3 fall=float3(.456,.518,.626);
    float3 limb=pow(max(.02,1.-min(1.,at.z*at.z)),.5*fall)*(1.+.5*fall);
    return sky.sunLight.rgb*sky.sunLight.w/(SKY_PI*radius*radius)*limb*cover*aboveGround(d,h,pixel)
        *skyThrough(through,smooth,h,max(d.y,skyHorizon(h)+1e-4));
}

// The dark seas of the moon: latitude and longitude of their middles in degrees, east positive, half their size from
// west to east and from south to north. Then bright young craters: place, size, reach of their rays.
static const float4 MOON_SEAS[22]={float4(34,-17,18,16),float4(27,18,11,10),float4(9,30,13,9),float4(2,38,9,6),float4(17,59,8,6),float4(-3,50,7,9),float4(-11,54,5,7),
    float4(-15,35,5.5,5.5),float4(-21,-15,12,8),float4(-16,-6,6,6),float4(-24,-39,6.5,6.5),float4(26,-59,11,16),float4(8,-54,14,12),float4(-5,-50,12,8),float4(47,-52,12,6),
    float4(57,-30,18,3.6),float4(57,2,18,3.4),float4(55,28,13,3),float4(13,4,4.5,4),float4(-9,-24,8,6),float4(6,-31,12,7),float4(44,-32,4.5,4)};
static const float4 MOON_CRATERS[7]={float4(-43,-11,2.2,34),float4(10,-20,2,13),float4(8,-38,1,9),float4(24,-47,1.2,8),float4(-9,61,2.6,7),float4(16,47,.8,8),float4(-33,-26,.8,9)};
float3 moonPoint(float latitude,float longitude) {
    float a=latitude*SKY_PI/180., b=longitude*SKY_PI/180.;
    return float3(cos(a)*sin(b),sin(a),cos(a)*cos(b));
}
// Share of light that the ground of the moon returns, beside its mean. n: x east, y north, z toward the earth.
float moonGround(float3 n,int octaves) {
    float3 bent=n;
    float size=4.3, much=.085;
    [loop] for(int k=0;k<4;++k) { // Shores with bays, islands and tongues.
        bent+=much*float3(nightNoise(n*size),nightNoise(n*size+31.),nightNoise(n*size+67.));
        size*=2.3; much*=.52;
    }
    bent=normalize(bent);
    float open=1.;
    [loop] for(int i=0;i<22;++i) {
        float4 s=MOON_SEAS[i];
        float3 p=moonPoint(s.x,s.y), east=normalize(float3(p.z,0,-p.x)), north=cross(p,east);
        float2 at=float2(dot(bent,east),dot(bent,north))/(s.zw*SKY_PI/180.);
        // Where two seas come close they run into one another. Some are darker than others.
        if(dot(bent,p)>0.) open*=1.-(.78+.22*frac(.618*i+.3))*(1.-smoothstep(.7,1.34,length(at)));
    }
    float sea=1.-open;
    float land=1.17+.16*nightClouds(n*9.,octaves)+.1*nightNoise(n*2.7+5.)-.05*n.y;
    float light=lerp(land,.52+.16*nightClouds(n*5.+11.,octaves),sea);
    [loop] for(int i=0;i<7;++i) {
        float4 s=MOON_CRATERS[i];
        float3 p=moonPoint(s.x,s.y), east=normalize(float3(p.z,0,-p.x)), away=n-p;
        float far=length(away)*180./SKY_PI, turn=atan2(dot(away,cross(p,east)),dot(away,east));
        float ray=.5+.5*nightNoise(float3(cos(turn),sin(turn),i)*4.5);
        light+=.3*((1.-smoothstep(0.,s.w,far))*smoothstep(.35,.9,ray)+1.-smoothstep(s.z,2.4*s.z,far))*(.5+.5*smoothstep(0.,s.z,far));
    }
    return light;
}
float moonHeight(float3 n) { // Craters of four sizes.
    float sum=0., size=1.;
    [loop] for(int k=0;k<4;++k) {
        float3 p=n*(4.5*size)+k*7.3, i=floor(p);
        [loop] for(int j=0;j<8;++j) {
            float3 c=i+float3(j&1,(j>>1)&1,j>>2);
            float3 r=.5+.5*float3(nightNoise(c*.73+.37),nightNoise(c*.61+9.1),nightNoise(c*.83+5.7));
            float q=length(p-c-.5*r)/(.2+.35*r.x);
            sum+=(1.7*smoothstep(.55,1.,q)-smoothstep(1.,1.4,q)-.7)/size*step(.45,r.y);
        }
        size*=2.1;
    }
    return sum;
}
// Share of light that a ball like the moon returns when seen at the angle p from the light. 1 when full.
float moonShare(float p) {
    p=clamp(p,.001,SKY_PI-.001);
    return max(1e-5,1.-sin(.5*p)*tan(.5*p)*log(1./tan(.25*p)));
}
float3 moonDisc(Texture2D<float4> through,SamplerState smooth,float3 d,float h,float pixel) {
    float radius=max(sky.moon.w,.75*pixel), wide=1.6*radius+2.*pixel;
    float3 away=d-sky.moon.xyz;
    [branch] if(dot(away,away)>wide*wide || sky.moonLight.g<=0.) return 0;
    float3 body=sky.moon.xyz, at=discPlace(d,body,radius);
    float cover=discCover(at.z,radius,pixel)*aboveGround(d,h,pixel);
    if(cover<=0.) return 0;
    float2 p=at.xy/max(1.,1.001*at.z); // The outermost pixel lies half outside.
    float3 side=normalize(cross(body,float3(0,1,0))+float3(1e-6,0,0)), over=cross(side,body);
    float3 n=side*p.x+over*p.y-body*sqrt(max(0.,1.-dot(p,p)));
    // Its north points to the pole around which the stars turn.
    float3 pole=sky.stars[2].xyz, east=normalize(cross(body,pole)+float3(1e-6,0,0)), north=cross(east,body);
    float3 own=float3(dot(n,east),dot(n,north),-dot(n,body));
    float detail=radius/pixel;
    float ground=moonGround(own,detail>60. ? 6 : 3);
    float phase=acos(clamp(-dot(sky.sun.xyz,body),-1.,1.));
    float3 bump=n;
    [branch] if(detail>12.) { // Shadows of the relief show where the light comes in flat.
        float3 e=float3(.012,0,0); float here=moonHeight(own);
        float3 slope=float3(moonHeight(own+e.xyy),moonHeight(own+e.yxy),moonHeight(own+e.yyx))-here;
        slope=east*slope.x+north*slope.y-body*slope.z;
        // Only there. In full light the moon shows no relief at all.
        float low=saturate(1.15-1.6*dot(n,sky.sun.xyz));
        bump=normalize(n-(slope-n*dot(slope,n))*(.8*low*low*smoothstep(0.,.8,sin(phase))*saturate(detail/60.)));
    }
    // Dust scatters back most of what falls on it, so a full moon is bright up to its edge. After Lommel and Seeliger.
    float fall=max(0.,dot(bump,sky.sun.xyz)+.003), seen=max(.02,-dot(n,body));
    float lit=2.*fall/(fall+seen)*smoothstep(-.01,.03,dot(n,sky.sun.xyz));
    float3 mean=sky.moonLight.rgb/(SKY_PI*radius*radius);
    float a=phase*180./SKY_PI, full=pow(10.,.4*(.026*a+4e-9*a*a*a*a));
    // The dark part sees the sunlit earth, which is blue.
    float3 earth=min(full,1e4)*1e-4*moonShare(SKY_PI-phase)*float3(.8,1.,1.35);
    return mean*ground*(lit/moonShare(phase)+earth)*cover*skyThrough(through,smooth,h,max(d.y,skyHorizon(h)+1e-4));
}

// Kilometres of a ray, up to the ground, that lie inside a shell of this height.
float shellLength(float h,float mu,float height) {
    float r=sky.ground.w, b=(r+h)*mu, c=(h-height)*(2.*r+h+height), q=b*b-c;
    if(q<=0.) return 0.;
    float far=-b+sqrt(q), ground=skyGround(h,mu);
    if(ground>0.) far=min(far,ground);
    return max(0.,far-max(0.,-b-sqrt(q)));
}
// The air glows a little at night, in a layer around 90 km. Overhead it is weakest, because the way through it is
// shortest there. No sky is ever darker than this.
// `clear`: what nightClear returns.
float3 nightClear(Texture2D<float4> through,SamplerState smooth,float3 d,float h) {
    return skyThrough(through,smooth,h,max(d.y,skyHorizon(h)+1e-4));
}
float3 nightAir(float3 clear,float3 d,float h) {
    if(sky.stars[1].w<=0.) return 0;
    float path=(shellLength(h,d.y,100.)-shellLength(h,d.y,85.))/15.;
    // What the air takes out of the way it also adds from everywhere, and most of the blue. So not all is lost near the
    // horizon, and the glow keeps its colour.
    float3 left=skyGround(h,d.y)>0. ? float3(h>85. ? 1. : 0.) : .25+.75*sqrt(lerp(clear,clear.ggg,.75));
    float faint=d.y<skyHorizon(h) && h<85. ? .15 : 0.;
    float3 light=sky.stars[1].w*float3(.9,1.,.92)*(path*left+faint);
    return sky.glow.x!=0. ? light*skyBand(h,d) : light; // A neutral look changes no bit.
}
float3 nightAir(Texture2D<float4> through,SamplerState smooth,float3 d,float h) {
    return sky.stars[1].w>0. ? nightAir(nightClear(through,smooth,d,h),d,h) : float3(0);
}

// From the directions of the star map, x to the spring point and z to the pole, to those of the milky way, x to its
// middle and z to its pole.
static const float3 GALAXY[3]={float3(-.0548756,-.8734371,-.4838350),float3(.4941094,-.4448296,.7469822),float3(-.8676661,-.1980764,.4559838)};
float3 starMap(float3 d) { return float3(dot(sky.stars[0].xyz,d),dot(sky.stars[1].xyz,d),dot(sky.stars[2].xyz,d)); }
float3 fromStarMap(float3 m) { return sky.stars[0].xyz*m.x+sky.stars[1].xyz*m.y+sky.stars[2].xyz*m.z; }

// The milky way as a picture, 1 where it is brightest: once around from left to right, 40 degrees up and down, finer
// near its middle line. csGalaxy draws it once. The way around counts quarters of a turn along a square instead of a
// circle, which needs no arc tangent.
static const float GALAXY_HIGH=.644; // Sine of those 40 degrees.
static const float GALAXY_PEAK=1.6; // Root of the most that the picture can hold. Its brightest place has 1.56 in red.
float2 galaxyPlace(float3 g) {
    float t=g.y/max(1e-6,abs(g.x)+abs(g.y)), turn=g.x>=0. ? t : (g.y<0. ? -2. : 2.)-t, b=g.z/GALAXY_HIGH;
    return float2(.5-.25*turn,.5-.5*sign(b)*sqrt(min(1.,abs(b))));
}
float3 galaxyWay(float2 uv) { // And back.
    float turn=2.-4.*uv.x, k=1.-2.*uv.y, z=sign(k)*k*k*GALAXY_HIGH;
    float2 around=normalize(float2(1.-abs(turn),abs(turn)<1. ? turn : sign(turn)*(2.-abs(turn))));
    return float3(around*sqrt(1.-z*z),z);
}
float3 milkyWay(Texture2D<float4> galaxy,SamplerState smooth,float3 clear,float3 d,float h) {
    if(sky.stars[2].w<=0. || skyGround(h,d.y)>0.) return 0;
    float3 m=starMap(d);
    float2 at=galaxyPlace(float3(dot(GALAXY[0],m),dot(GALAXY[1],m),dot(GALAXY[2],m)));
    // The seam lies opposite to its middle, where the filter must not go around.
    float2 size; galaxy.GetDimensions(size.x,size.y);
    at.x=clamp(at.x,.5/size.x,1.-.5/size.x);
    float3 c=galaxy.SampleLevel(smooth,at,0).rgb;
    c*=GALAXY_PEAK;
    return sky.stars[2].w*c*c*clear;
}

// A star by its number. The first is the brightest. How many there are of each brightness, how they gather toward the
// milky way and in clusters, and their colours follow the counts of real ones.
struct Star {
    float3 direction; // In the scene, as it is seen.
    float3 light;     // Illuminance.
    float magnitude;
};
float4 starChance(uint n) {
    uint4 v=n*uint4(1664525u,22695477u,1103515245u,2654435761u)+uint4(1013904223u,1u,12345u,907633515u);
    v^=v>>16; v+=v.yzwx*v.wxyz; v^=v>>15; v*=1597334673u; v^=v>>16;
    return float4(v>>8)/16777216.;
}
Star starAt(uint n,Texture2D<float4> through,SamplerState smooth,float h) {
    float4 a=starChance(n), b=starChance(n+0x9e3779b9u);
    Star s;
    s.magnitude=3.+log2((float(n)+.7)/171.)/(.49*3.3219281);
    float3 g;
    if(b.w<.018 && n>30u) { // In one of 40 open clusters.
        uint c=min(39u,uint(a.x*a.x*40.)); float4 k=starChance(c+77777u), e=starChance(c+99999u);
        float l=2.*SKY_PI*k.x, z=(k.y-.5)*.3;
        float3 middle=float3(cos(l)*sqrt(1.-z*z),sin(l)*sqrt(1.-z*z),z);
        float wide=(.004+.02*e.x*e.x)*sqrt(-2.*log(max(1e-6,a.y))), t=2.*SKY_PI*a.z;
        float3 side=normalize(cross(middle,float3(0,0,1))), over=cross(side,middle);
        g=normalize(middle+side*(wide*cos(t))+over*(wide*sin(t)));
    } else {
        float l=2.*SKY_PI*a.x, z=2.*a.y-1.;
        float near=saturate(.12+.055*s.magnitude); // Faint ones are far and lie in the disc.
        if(b.z<near) {
            z=clamp(sign(z)*-log(max(1e-4,1.-abs(z)))*.13,-1.,1.);
            if(b.y<.45) l=(a.x-.5)*abs(a.x-.5)*4.*SKY_PI; // And more of them toward its middle.
        }
        g=float3(cos(l)*sqrt(1.-z*z),sin(l)*sqrt(1.-z*z),z);
    }
    float3 d=fromStarMap(GALAXY[0]*g.x+GALAXY[1]*g.y+GALAXY[2]*g.z);
    if(d.y<.9 && d.y>-.03) d=normalize(d+(float3(0,1,0)-d*d.y)*skyLift(d.y+skyLift(d.y))); // As the air lifts it.
    s.direction=d;
    // Colour index, then temperature after Ballesteros, then a black body at the three wavelengths beside the sun.
    float t=b.x, index=t<.38 ? -.2+.75*t : t<.68 ? .1+2.*(t-.38) : .75+2.6*(t-.68);
    float heat=4600.*(1./(.92*index+1.7)+1./(.92*index+.62));
    float3 color=float3(11.84,21.78,54.2)/float3(1.6965,1.8515,2.0347)/(exp(min(40.,float3(23587.,26644.,31973.)/heat))-1.);
    color=lerp(1.,color/color.g,.85*saturate(1.2-.22*s.magnitude)); // An eye sees colours in the brightest only.
    // Twinkling: more, slower and in colours where the way through the air is long.
    float way=1./max(.08,d.y), much=min(.55,.06*pow(way,1.4)), turn=sky.clock.x*(9.+7.*b.y)+a.w*40.;
    float3 shift=saturate(.12*(way-2.))*float3(0,1.3,2.6);
    float3 blink=1.+much*(.6*sin(turn+shift)+.4*sin(2.17*turn+1.7*shift+a.z*9.));
    if(sky.glow.y!=1.) blink=1.+(blink-1.)*sky.glow.y;
    float low=skyHorizon(h);
    s.light=0;
    if(d.y>low) s.light=sky.stars[0].w*exp2(-1.3287713*s.magnitude)*color*blink*skyThrough(through,smooth,h,max(d.y,low+1e-4));
    if(sky.moonLight.g>0. && dot(d,sky.moon.xyz)>cos(sky.moon.w)) s.light=0; // Behind the moon.
    return s;
}
// A star is a soft spot of the same size whatever its brightness: this share of its light for each square pixel, at a
// distance in pixels. Its sum does not change while the spot moves by parts of a pixel, so nothing shimmers.
static const float STAR_SIZE=3.;
float starSpot(float2 away) { return exp(-dot(away,away)/(2.*.6*.6))/(2.*SKY_PI*.6*.6); }

#ifdef GALAXY_PASS
#include "types.slang"
static const uint GALAXY_STRIP=16u;
[[vk::binding(8,0)]] [format("rgba8")] WTexture2D<float4> galaxyOut : register(u0);
// Looks through a disc of stars from the place of the sun, 8 kiloparsec from its middle. Dust lies in a thinner sheet,
// in arms and clouds, and most of the dark lanes are near. That is what gives the band its shape.
[numthreads(8,8,1)]
void csGalaxy(uint3 id:SV_DispatchThreadID) {
    uint2 size; galaxyOut.GetDimensions(size.x,size.y);
    id.y+=uint(sky.work.x)*GALAXY_STRIP; // A few rows in a frame, so that nothing stalls.
    if(any(id.xy>=size)) return;
    float2 uv=(id.xy+.5)/size;
    float3 d=galaxyWay(uv), light=0, left=1.;
    const int steps=72;
    float from=.04;
    [loop] for(int i=0;i<steps;++i) {
        float to=.04*pow(550.,(i+1.)/steps), t=.5*(from+to);
        float3 p=float3(-8,0,.02)+d*t; float around=length(p.xy), high=abs(p.z);
        float arm=.5+.5*cos(2.*atan2(p.y,p.x)-2./.22*log(max(.3,around)/3.));
        float rough=nightClouds(p*float3(1.1,1.1,2.4)+3.,5), fine=nightClouds(p*float3(4.3,4.3,9.)+40.,5);
        float stars=exp(-around/2.8-high/(.24+.02*around))*(.6+.8*arm*arm)*(1.+1.3*fine);
        float3 bulge=3.2*exp(-length(p*float3(1,1.3,1.9))/.62)*float3(1.3,1.,.62);
        float dust=exp(-high/.085-around/6.)*smoothstep(1.2,3.5,around)*(.35+.9*arm);
        float cloud=max(0.,rough*1.6+fine*1.2+.08); dust*=cloud*cloud*7.+.12;
        float3 loss=dust*float3(1.55,1.9,2.55), step=exp(-loss*(to-from));
        float birth=max(0.,nightNoise(p*1.7+90.)-.42)*arm*exp(-high/.05)*6.; // Red gas around young stars.
        light+=left*(stars*(1.+birth*float3(3.2,.2,.9))*float3(1.02,1.,.93)+bulge)*(to-from)*exp(-.5*loss*(to-from));
        left*=step;
        from=to;
    }
    light*=.62*(1.-smoothstep(.7,1.,abs(1.-2.*uv.y))); // Fades before the picture ends.
    // A root spends the 256 steps where eyes see them. Grain as wide as a step hides it.
    float grain=frac(52.9829189*frac(dot(float2(id.xy),float2(.06711056,.00583715))))-.5;
    galaxyOut.Store(id.xy,float4(sqrt(light)/GALAXY_PEAK+grain/255.,1));
}
#endif
#endif
