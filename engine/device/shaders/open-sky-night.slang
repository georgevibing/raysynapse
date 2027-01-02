// Celestial objects of Quality::openSky behind the air: sun, moon, stars, milky way and airglow. Every function returns
// light at the three wavelengths of open-sky.slang, not exposed, as it reaches the eye. Textures are parameters,
// because the picture and the tables use different bindings. All content is generated: the dark areas of the moon from
// the positions of its seas, the milky way from a list of its large features and noise, the stars from statistics.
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

// Atmospheric refraction at an apparent elevation, in radians. After Bennett.
float skyLift(float y) {
    float seen=max(-1.,asin(clamp(y,-1.,1.))*180./SKY_PI);
    return 2.909e-4*min(1.5,sky.molecules.g/.0123)/max(.02,tan((seen+7.31/(seen+4.4))*SKY_PI/180.));
}
// Position on the disc of a body, in its radii: x to the right, y up, without refraction. Near the horizon refraction
// is stronger at the lower edge, which flattens the disc. z: distance from its middle.
float3 discPlace(float3 d,float3 body,float radius) {
    float3 side=normalize(cross(body,float3(0,1,0))+float3(1e-6,0,0)), over=cross(side,body), away=d-body;
    float2 p=float2(dot(away,side),dot(away,over)-(skyLift(d.y)-skyLift(body.y)))/radius;
    return float3(p,dot(d,body)>0. ? length(p) : 1e6);
}
// Share of a pixel that the disc covers. Its size is at least one pixel; a smaller disc becomes fainter instead, which
// avoids flicker.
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
    // Limb darkening: the edge is darker and redder than the middle.
    float3 fall=float3(.456,.518,.626)*sky.nightLook.z;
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
// Albedo of the moon relative to its mean. n: x east, y north, z toward the earth.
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
        // Adjacent seas merge. Their darkness varies.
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
// Phase function of a Lommel-Seeliger sphere at the phase angle p. 1 when full.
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
    // Its north points to the pole of the star map.
    float3 pole=sky.stars[2].xyz, east=normalize(cross(body,pole)+float3(1e-6,0,0)), north=cross(east,body);
    float3 own=float3(dot(n,east),dot(n,north),-dot(n,body));
    float detail=radius/pixel;
    float ground=moonGround(own,detail>60. ? 6 : 3);
    float phase=acos(clamp(-dot(sky.sun.xyz,body),-1.,1.));
    float3 bump=n;
    [branch] if(detail>12.) { // The relief casts shadows at grazing light.
        float3 e=float3(.012,0,0); float here=moonHeight(own);
        float3 slope=float3(moonHeight(own+e.xyy),moonHeight(own+e.yxy),moonHeight(own+e.yyx))-here;
        slope=east*slope.x+north*slope.y-body*slope.z;
        // Only near the terminator. In full light the moon shows no relief.
        float low=saturate(1.15-1.6*dot(n,sky.sun.xyz));
        bump=normalize(n-(slope-n*dot(slope,n))*(.8*low*low*smoothstep(0.,.8,sin(phase))*saturate(detail/60.)));
    }
    // Lommel-Seeliger reflection: a full moon is bright up to its edge.
    float fall=max(0.,dot(bump,sky.sun.xyz)+.003), seen=max(.02,-dot(n,body));
    float lit=2.*fall/(fall+seen)*smoothstep(-.01,.03,dot(n,sky.sun.xyz));
    float3 mean=sky.moonLight.rgb/(SKY_PI*radius*radius);
    float a=phase*180./SKY_PI, full=pow(10.,.4*(.026*a+4e-9*a*a*a*a));
    // Earthshine on the dark part, which is blue.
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
// Airglow, a layer around 90 km. Weakest overhead, where the path through it is shortest. It is the minimum brightness
// of the sky.
// `clear`: what nightClear returns.
float3 nightClear(Texture2D<float4> through,SamplerState smooth,float3 d,float h) {
    return skyThrough(through,smooth,h,max(d.y,skyHorizon(h)+1e-4));
}
float3 nightAir(float3 clear,float3 d,float h) {
    if(sky.stars[1].w<=0.) return 0;
    float path;
    [branch] if(h<60.) { // The layer is treated as thin from below.
        float at=(sky.ground.w+h)/(sky.ground.w+92.5);
        path=skyGround(h,d.y)>0. ? 0. : 1./sqrt(max(1e-4,1.-at*at*(1.-d.y*d.y)));
    } else path=(shellLength(h,d.y,100.)-shellLength(h,d.y,85.))/15.;
    // Scattered airglow replaces a part of the light that the air removes, mostly in blue. So it is not fully
    // attenuated near the horizon, and keeps its colour.
    float3 left=skyGround(h,d.y)>0. ? float3(h>85. ? 1. : 0.) : .25+.75*sqrt(lerp(clear,clear.ggg,.75));
    float faint=d.y<skyHorizon(h) && h<85. ? .15 : 0.;
    // Grey overhead, and slightly greener at low elevation, where the path through the layer is long.
    float3 light=sky.stars[1].w*lerp(float3(.95,1.,1.06),float3(.98,1.,.84),smoothstep(2.4,5.,path))*(path*left+faint);
    return sky.glow.x!=0. ? light*skyBand(h,d) : light; // A neutral look leaves the result bit-identical.
}
float3 nightAir(Texture2D<float4> through,SamplerState smooth,float3 d,float h) {
    return sky.stars[1].w>0. ? nightAir(nightClear(through,smooth,d,h),d,h) : float3(0);
}

// From the directions of the star map, x to the spring point and z to the pole, to those of the milky way, x to its
// middle and z to its pole.
static const float3 GALAXY[3]={float3(-.0548756,-.8734371,-.4838350),float3(.4941094,-.4448296,.7469822),float3(-.8676661,-.1980764,.4559838)};
float3 starMap(float3 d) { return float3(dot(sky.stars[0].xyz,d),dot(sky.stars[1].xyz,d),dot(sky.stars[2].xyz,d)); }
float3 fromStarMap(float3 m) { return sky.stars[0].xyz*m.x+sky.stars[1].xyz*m.y+sky.stars[2].xyz*m.z; }

// The milky way as a picture: galactic longitude from left to right, latitude 40 degrees up and down, finer near the
// middle line. csGalaxy draws it once. Longitude counts quarters of a turn along a square instead of a circle, which
// avoids an arc tangent. Alpha holds the red gas separately, so a change of its strength needs no redraw.
static const float GALAXY_HIGH=.644, GALAXY_LOW=.3; // Sine of those 40 degrees. Step at the middle line beside an even one.
static const float GALAXY_PEAK=1.9, GALAXY_GAS=2.;  // Square roots of the largest values that the picture can hold.
float2 galaxyPlace(float3 g) {
    float t=g.y/max(1e-6,abs(g.x)+abs(g.y)), turn=g.x>=0. ? t : (g.y<0. ? -2. : 2.)-t, b=min(1.,abs(g.z)/GALAXY_HIGH);
    float k=(sqrt(GALAXY_LOW*GALAXY_LOW+4.*(1.-GALAXY_LOW)*b)-GALAXY_LOW)/(2.*(1.-GALAXY_LOW));
    return float2(.5-.25*turn,.5-.5*sign(g.z)*k);
}
float3 galaxyWay(float2 uv) { // Inverse of galaxyPlace.
    float turn=2.-4.*uv.x, k=1.-2.*uv.y, z=k*(GALAXY_LOW+(1.-GALAXY_LOW)*abs(k))*GALAXY_HIGH;
    float2 around=normalize(float2(1.-abs(turn),abs(turn)<1. ? turn : sign(turn)*(2.-abs(turn))));
    return float3(around*sqrt(1.-z*z),z);
}
float4 galaxyRead(Texture2D<float4> galaxy,SamplerState smooth,float3 g) {
    float2 at=galaxyPlace(g), size; galaxy.GetDimensions(size.x,size.y);
    at.x=clamp(at.x,.5/size.x,1.-.5/size.x); // The seam opposite to the galactic centre must not be filtered across.
    float4 c=galaxy.SampleLevel(smooth,at,0)*float4(GALAXY_PEAK,GALAXY_PEAK,GALAXY_PEAK,GALAXY_GAS);
    return c*c;
}
// `m`: the direction in the star map. `band`: its natural brightness there, 0 to about 1.
float3 milkyWay(Texture2D<float4> galaxy,SamplerState smooth,float3 clear,float3 m,out float band) {
    band=0.;
    if(sky.stars[2].w<=0.) return 0;
    float4 c=galaxyRead(galaxy,smooth,float3(dot(GALAXY[0],m),dot(GALAXY[1],m),dot(GALAXY[2],m)));
    band=c.g;
    // More contrast makes the dust darker and the clouds of stars brighter.
    if(sky.galaxyLook.w!=1.) c.rgb*=pow((c.g+.03)/.23,sky.galaxyLook.w-1.);
    // Red hydrogen, nearly white where it is brightest.
    float3 gas=c.a*sky.nightLook.x*lerp(float3(.42,.13,.19),float3(.45,.32,.38),c.a/(1.+c.a));
    return sky.stars[2].w*sky.galaxyLook.rgb*(c.rgb+gas)*clear;
}

// A star by its number, brightest first. The counts for each brightness, the density toward the milky way and in
// clusters, and the colours follow star counts.
struct Star {
    float3 direction; // In the scene, with refraction.
    float magnitude;
    float3 inGalaxy;  // Its direction in the map of the milky way.
    float4 a,b;       // Random numbers of the star.
};
float4 starChance(uint n) {
    uint4 v=n*uint4(1664525u,22695477u,1103515245u,2654435761u)+uint4(1013904223u,1u,12345u,907633515u);
    v^=v>>16; v+=v.yzwx*v.wxyz; v^=v>>15; v*=1597334673u; v^=v>>16;
    return float4(v>>8)/16777216.;
}
// The position is computed first, because most stars lie outside the picture, then the brightness.
Star starPlace(uint n) {
    float4 a=starChance(n), b=starChance(n+0x9e3779b9u);
    Star s;
    s.a=a; s.b=b;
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
        float near=saturate(.12+.055*s.magnitude); // Faint ones are far and concentrated in the disc.
        if(b.z<near) {
            z=clamp(sign(z)*-log(max(1e-4,1.-abs(z)))*.13,-1.,1.);
            if(b.y<.45) l=(a.x-.5)*abs(a.x-.5)*4.*SKY_PI; // Higher density toward its middle.
        }
        g=float3(cos(l)*sqrt(1.-z*z),sin(l)*sqrt(1.-z*z),z);
    }
    float3 d=fromStarMap(GALAXY[0]*g.x+GALAXY[1]*g.y+GALAXY[2]*g.z);
    if(d.y<.9 && d.y>-.03) d=normalize(d+(float3(0,1,0)-d*d.y)*skyLift(d.y+skyLift(d.y))); // With refraction.
    s.direction=d;
    s.inGalaxy=g;
    return s;
}
// Its illuminance. `wink`: strength of the twinkling, 1 as in nature.
float3 starShine(Star s,Texture2D<float4> through,Texture2D<float4> galaxy,SamplerState smooth,float h,float wink) {
    float3 d=s.direction; float4 a=s.a, b=s.b; float low=skyHorizon(h);
    if(d.y<=low || (sky.moonLight.g>0. && dot(d,sky.moon.xyz)>cos(sky.moon.w))) return 0; // Occluded by the earth or the moon.
    float3 g=s.inGalaxy; float shown=1.;
    [branch] if(s.magnitude>4.5 && abs(g.z)<.2 && sky.stars[2].w>0.) { // Most faint ones lie behind the dark clouds.
        float x=max(0.,g.x), clear=galaxyRead(galaxy,smooth,g).g/(.05+.2*x*x*x*x);
        shown=saturate(1.5-6.*(a.w-clear));
    }
    // Colour index, then temperature after Ballesteros, then a black body at the three wavelengths beside the sun.
    float t=b.x, index=t<.38 ? -.2+.75*t : t<.68 ? .1+2.*(t-.38) : .75+2.6*(t-.68);
    float heat=4600.*(1./(.92*index+1.7)+1./(.92*index+.62));
    float3 color=float3(11.84,21.78,54.2)/float3(1.6965,1.8515,2.0347)/(exp(min(40.,float3(23587.,26644.,31973.)/heat))-1.);
    // The eye sees colour in bright stars only.
    color=pow(color/color.g,.95*saturate(1.25-.17*s.magnitude)*sky.starLook.z);
    // Twinkling: stronger, slower and coloured where the path through the air is long.
    float way=1./max(.08,d.y), much=min(.55,.06*pow(way,1.4)), turn=sky.clock.x*(9.+7.*b.y)+a.w*40.;
    float3 shift=saturate(.12*(way-2.))*float3(0,1.3,2.6);
    float3 blink=1.+much*wink*(.6*sin(turn+shift)+.4*sin(2.17*turn+1.7*shift+a.z*9.));
    float own=sky.stars[0].w*exp2(-1.3287713*s.magnitude)*sky.starLook.y*sky.starLook.y
        *pow(max(1e-6,sky.starLook.x),saturate(.25*s.magnitude-.5)); // Relative to bright ones, from the second magnitude to the sixth.
    return own*shown*color*blink*skyThrough(through,smooth,h,max(d.y,low+1e-4));
}
// A star is a soft spot of constant size with faint wings, as from scattering in a lens or an eye. The wings are
// visible only around bright stars, which look larger by them. Returns the share of its light for each square pixel, at
// a distance in pixels. The sum does not depend on the subpixel position, which avoids shimmer. `wings`: their share.
float starSpot(float2 away,float wings,float reach) {
    float r=dot(away,away), edge=saturate(1.-r/(reach*reach)), wide=1.+.25*r;
    return exp(-r/(2.*.6*.6))/(2.*SKY_PI*.6*.6)+wings*edge*edge/(4.*SKY_PI*wide*wide);
}

// Stars that are too faint and numerous to draw individually, from magnitude 6.8 to 10: one in each cell of a cube
// around the earth. A pixel tests the four cells that can reach it, so the cost is constant. They have no colour. `m`:
// the direction in the star map, `f`: that of the camera in it. `size`: solid angle of the pixel. optics.z fades all of
// them evenly in a picture so wide that a cell is only a few pixels large.
static const float CARPET=264.; // Cells along an edge of the cube, as skyView() has it.
struct Carpet {
    float2 inside,wide;   // From the pixel to its first cell, in cells, and their size on the face of the cube.
    float2 along,stretch; // Foreshortening on that face, and the stretch at the edge of a flat picture.
    float scale,flat,some;
};
float carpetStar(Carpet k,uint n,float2 cell) {
    n^=n>>15; n*=1597334673u; n^=n>>16;
    float3 c=float3(uint3(n,n>>8,n>>16)&255u)/255.;
    float2 v=k.wide*(k.inside+cell+c.xy); // Offset to the star.
    float a=dot(k.along,v), b=dot(k.stretch,v), spot=saturate(1.-k.scale*(k.flat*dot(v,v)-a*a+b*b)); // The same width as a single star.
    float z=saturate(1.-k.some*c.z), z2=z*z, z4=z2*z2; // The count triples with each magnitude.
    spot*=spot;
    return spot*spot*(.1*z+.9*z4*z4);
}
float starCarpet(float3 m,float3 f,float size,float band) {
    float facing=dot(m,f);
    float3 a=abs(m); bool x=a.x>=max(a.y,a.z), y=a.y>=a.z;
    float3 q=x ? m : y ? m.yzx : m.zxy, g=x ? f : y ? f.yzx : f.zxy;
    // The place on a face of the cube in cells, which all have nearly the same size in the sky.
    float2 t=q.yz/q.x, at=((1.2-.2*t*t)*t*.5+.5)*CARPET, first=clamp(floor(at-.5),0.,CARPET-2.);
    Carpet k;
    k.inside=first-at; k.wide=2./(CARPET*(1.2-.6*t*t));
    k.flat=q.x*q.x; k.along=k.flat*t; k.stretch=q.x/facing*g.yz-k.along;
    k.scale=facing/(3.6*size); k.some=1./(.55+.45*saturate(5.*band)); // Fewer beside the band and in front of its dark clouds.
    uint row=uint(CARPET), n=(row*row*((x ? 0u : y ? 2u : 4u)+(q.x<0. ? 1u : 0u))+uint(first.x+CARPET*first.y));
    const uint odd=2654435761u;
    float sum=carpetStar(k,n*odd,0.)+carpetStar(k,(n+1u)*odd,float2(1,0))+carpetStar(k,(n+row)*odd,float2(0,1))+carpetStar(k,(n+row+1u)*odd,1.);
    // In the band many overlap and add up.
    return sky.stars[0].w*1.9e-3*sky.starLook.x*sky.starLook.y*sky.starLook.y*(1.+2.*saturate(2.*band-.2))*sky.optics.z*sum/(.72*SKY_PI*size);
}

#ifdef GALAXY_PASS
#include "types.slang"
static const uint GALAXY_STRIP=32u;
[[vk::binding(8,0)]] [format("rgba8")] WTexture2D<float4> galaxyOut : register(u0);
// Large features of the milky way, as soft spots in degrees: along the band and off its middle line, half their size
// both ways, strength. Noise shapes their edges. First ten bright clouds of stars and near galaxies, then fourteen dark
// clouds, then the red gas around young stars.
static const float GALAXY_SPOTS[215]={
    13,-1.6,2.2,1,.24, 27,-3,5,2.4,.12, 74,2.5,13,3.6,.08, -30,-1,11,2.6,.19, -72,-.6,9,2.8,.13, -79.5,-32.9,3.4,2.8,.26, 121.2,-21.6,1.5,.5,.12,
    -57,-44.3,1.3,1.6,.12, -104,-2,14,4,.04, 133,-4,6,2.5,.02,
    -57,-.3,3.2,2.6,1, -7,16,6,3.2,.77, -2,10.5,8,2,.72, 82,1.6,4.5,2.4,.81, 108,13,9,4,.45, 170,-14,10,5,.5, -95,1.5,8,2.2,.5, -22,11,6,3,.45,
    140,4,12,3,.4, -152,-12,6,4,.36, 1,-18,2.2,.7,.54, 22,-5,3.4,1.2,.45, 9,3.4,4,1,.45, -38,2.6,8,1.2,.45,
    6,-1.2,.55,.4,1.2, 17,.8,.5,.45,.9, 15.1,-.7,.35,.3,1.2, -72.5,-.7,1,.8,1.5, 85,-.8,1.5,1.2,.8, 78,1.8,2.8,1.8,.35, 135,1,1.4,.9,.5,
    -153.7,-2.1,.8,.7,.7, -151,-19.4,.34,.28,1.6, -153.5,-16.8,.45,.25,.5, 160.4,-12.4,1.6,.5,.4, -9,.6,.6,.5,.8, -6.8,.9,.6,.4,.9, -98,0,5,4,.1,
    -55,-1.8,.6,.4,.4, -165,.2,.8,.8,.3, 7.5,-.2,.3,.3,.8, -25,1.2,1,.7,.5, 99,3.6,.9,.8,.3};
float galaxySpots(float2 at,int first,int end) {
    float sum=0.;
    [loop] for(int i=5*first;i<5*end;i+=5) {
        float x=at.x-GALAXY_SPOTS[i]; x-=360.*round(x/360.);
        float2 p=float2(x,at.y-GALAXY_SPOTS[i+1])/float2(GALAXY_SPOTS[i+2],GALAXY_SPOTS[i+3]);
        sum+=GALAXY_SPOTS[i+4]*exp(-min(30.,dot(p,p)));
    }
    return sum;
}
float galaxyThreads(float3 p) { // Filaments: zero crossings of the noise, with finer ones along them.
    float sum=0., a=.62, w=1.;
    [loop] for(int i=0;i<6;++i) {
        float r=1.-min(1.,2.2*abs(nightNoise(p))); r*=r;
        sum+=a*r*w; w=saturate(1.6*r); p=p.yzx*2.13+11.3; a*=.6;
    }
    return sum;
}
// Seen from the earth: a disc of stars edge-on, its central bulge, and dust in front of both, whose great rift forks
// beside the middle. Dust absorbs mostly blue, so light through it is warm.
[numthreads(8,8,1)]
void csGalaxy(uint3 id:SV_DispatchThreadID) {
    uint2 size; galaxyOut.GetDimensions(size.x,size.y);
    id.y+=uint(sky.work.x)*GALAXY_STRIP; // A few rows in each frame, which spreads the cost.
    if(any(id.xy>=size)) return;
    float2 uv=(id.xy+.5)/size;
    float3 g=galaxyWay(uv), p=6.*g;
    float3 bent=g+float3(.1,.1,.08)*float3(nightClouds(p,6),nightClouds(p+float3(31,0,0),6),nightClouds(p+float3(67,0,0),6));
    float turn=180./SKY_PI;
    float2 own=turn*float2(atan2(g.y,g.x),asin(g.z)), at=turn*float2(atan2(bent.y,bent.x),asin(clamp(bent.z,-1.,1.)));
    float close=exp(-abs(own.x)/55.), away=abs(at.y+.3), l=at.x;
    float disc=(.045+close*(.3*close+.05))*(.75*exp(-away/(3.2+close))+.25*exp(-away/8.))+.003;
    // Stars form clouds of one to six degrees, and dust forms small dark ones in front of them. Both thin out away from
    // the band.
    float3 mild=g+.45*(bent-g); float side=at.y/9.; side=exp(-side*side);
    float lump=(.3+.7*side)*(.4+.6*close)*nightClouds(mild*20.+float3(71,0,0),6);
    float knots=exp(1.6*nightClouds(bent*9.+float3(3,0,0),6)+4.*lump);
    disc=disc*knots+galaxySpots(at,0,10);
    float r=length(float2(own.x/9.,(own.y+.9)/(own.y>-.9 ? 4.8 : 3.7))), core=.72*sqrt(knots)*exp(-1.25*r*r/(1.+.62*r));
    // Two arms of the rift: middle line, half width, strength.
    float x=(l-27.)/17.;
    float3 high=float3(.8+4.7*smoothstep(0.,1.,(58.-l)/34.)+1.6*smoothstep(0.,1.,(12.-l)/18.),1.7+3.*exp(-x*x)+.6*smoothstep(0.,1.,(12.-l)/16.),
                       1.05*smoothstep(0.,1.,(98.-l)/14.)*smoothstep(-26.,-2.,l));
    float3 low=float3(.2+.9*smoothstep(0.,1.,(40.-l)/32.)-.7*smoothstep(0.,1.,(-10.-l)/30.),1.5+.5*close,
                      .45+.5*smoothstep(0.,1.,(48.-l)/24.)*smoothstep(-110.,-20.,l));
    float2 off=(at.y-float2(high.x,low.x))/float2(high.y,low.y), arms=float2(high.z,low.z)*exp(-off*off);
    float across=at.y/(6.+3.*close), band=exp(-across*across);
    float rough=nightClouds(bent*15.+float3(40,0,0),7), thread=galaxyThreads(bent*11.+float3(9,0,0)), small=(.15+.85*side)*(.3+.7*close)*nightClouds(mild*26.+float3(90,0,0),6);
    float deep=max(0.,max(max(arms.x,arms.y),galaxySpots(at,10,24))+.75*rough+.45*thread-.57), thin=max(0.,.3*band+.7*rough+.4*thread+2.*small-.28);
    float dust=6.5*deep*deep/(.22+deep)+3.2*thin*thin/(.12+thin)*(.35+.65*band);
    float3 left=exp(-dust*float3(.78,1.,1.3)); // Some stars are in front of the dust, so it is never black.
    float3 light=disc*float3(.94,1.,1.2)*lerp(left,1.,.11)+core*float3(1.2,1.,.7)*lerp(left,1.,.05);
    float gas=galaxySpots(at,24,43);
    // Beside dark clouds, not in them, with frayed outer edges.
    [branch] if(gas>.004) gas*=3.2*clamp(1.3*sqrt(min(1.,gas))-.3+3.*nightClouds(g*80.+float3(3,0,0),5),0.,1.6)*exp(-.8*dust);
    // Stars that are too faint and numerous to resolve.
    int2 cell=int2(floor(own*size.x/360.));
    float grain=min(4.,-log(1.0001-starChance(uint(cell.x*4096+cell.y)).x))-.98;
    light*=1.5*(1.+.1*grain)*(1.-smoothstep(.75,1.,abs(1.-2.*uv.y))); // Fades before the picture ends.
    // A square root gives dark values more of the 256 steps. Noise of one step hides the quantization.
    float hide=frac(52.9829189*frac(dot(float2(id.xy),float2(.06711056,.00583715))))-.5;
    galaxyOut.Store(id.xy,sqrt(float4(light,max(0.,gas)))/float4(GALAXY_PEAK,GALAXY_PEAK,GALAXY_PEAK,GALAXY_GAS)+hide/255.);
}
#endif
#endif
