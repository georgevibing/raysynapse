// Include after constants.slang. Units are km inside this file and m in
// the host scene. All radiance is linear and unexposed. Positive Y is up.
// A single immutable 512x256 base level is shared between both passes.
#ifdef ATMOSPHERE_TEST
#define SKY_IMAGE uint
#define SKY_FILTER uint
#else
#define SKY_IMAGE Texture2D<float4>
#define SKY_FILTER SamplerState
float4 airLoad(SKY_IMAGE data,int x) {return data.Load(int3(x,0,0));}
float3 airRead(SKY_IMAGE data,SKY_FILTER state,float2 texel) {
    return data.SampleLevel(state,(texel+.5)/float2(512,256),0).xyz;
}
#endif

struct AirModel {
    float radius,top,ozoneWidth,ozoneCentre;
    float3 molecular,ozone;
    float dust,albedo,g,airScale,dustScale,solarRadius;
    float3 ground;
};

AirModel airModel(SKY_IMAGE data) {
    float4 shell=airLoad(data,0), gas=airLoad(data,1), aerosol=airLoad(data,2);
    float4 absorb=airLoad(data,3), surface=airLoad(data,4);
    AirModel a;
    a.radius=shell.x+shell.y*.001;
    a.top=shell.z;
    a.ozoneWidth=shell.w;
    a.ozoneCentre=absorb.w;
    a.molecular=gas.xyz*.001;
    a.ozone=absorb.xyz*.001;
    a.dust=aerosol.x*.001;
    a.albedo=aerosol.y;
    a.g=aerosol.z;
    a.airScale=-1./gas.w;
    a.dustScale=-1./aerosol.w;
    a.solarRadius=surface.w;
    a.ground=surface.xyz;
    return a;
}

float airHorizon(float radius,float h) {
    return -sqrt(max(0.,h*(2.*radius+h)))/(radius+h);
}
float3 airSun(SKY_IMAGE data,SKY_FILTER state,AirModel a,float h,float mu,float y) {
    float low=airHorizon(a.radius,h)-a.solarRadius;
    float u=sqrt(saturate((mu-low)/(1.-low)));
    return airRead(data,state,float2(511.*u,1.+191.*y));
}
float airMultipleX(float mu) {
    return 63.5*(1.+sign(mu)*sqrt(saturate(abs(mu))));
}
// delta is radius^2 minus the squared planetary radius. Avoid subtracting
// rounded planetary coordinates when the observer is centimetres above ground.
float airHeight(float radius,float delta) {
    return max(0.,delta)/(radius+sqrt(max(0.,radius*radius+delta)));
}
// See configureAtmosphere. The shared resolve uses reserved[2].zw for output size.
float2 airSettings() { return frame.finishBloom.w>=4. ? frame.fog.zw : frame.reserved[2].zw; }
float airEye(AirModel a) {return clamp(airSettings().x*.001,0.,a.top);}

float3 atmosphereSun(SKY_IMAGE data,SKY_FILTER state,float3 position) {
    AirModel a=airModel(data);
    float3 local=(position-frame.eyeTime.xyz)*.001;
    float h=airEye(a);
    float r=a.radius+h;
    float altitude=airHeight(a.radius,h*(2.*a.radius+h)+2.*r*local.y+dot(local,local));
    float mu=(r*frame.direction.y+dot(local,frame.direction.xyz))/(a.radius+altitude);
    return airSun(data,state,a,altitude,mu,sqrt(saturate(altitude/a.top)));
}


// Rows 193+ contain the source after a directional final event. Bilinear
// interpolation over solar elevation and fourth-root altitude, repeated
// for the four closest relative azimuth and view elevation pairs.
float3 airAmbient(SKY_IMAGE data,SKY_FILTER state,float mus,float muv,float c,float v) {
    float2 w=saturate(float2(mus*mus,muv*muv));
    float az=(c-mus*muv)*rsqrt(max((1.-w.x)*(1.-w.y),1.e-10));
    float fa=9.*sqrt(sqrt(saturate(.5-.5*az)));
    float fv=4.*(1.+sign(muv)*sqrt(saturate(abs(muv))));
    float2 base=min(floor(float2(fa,fv)),float2(8.,7.));
    float2 blend=float2(fa,fv)-base;
    float2 tc=float2(23.5*(1.+sign(mus)*sqrt(saturate(abs(mus)))),193.+6.*sqrt(v))+base*float2(48.,7.);
    float3 lo=lerp(airRead(data,state,tc),airRead(data,state,tc+float2(48,0)),blend.x);
    float3 hi=lerp(airRead(data,state,tc+float2(0,7)),airRead(data,state,tc+float2(48,7)),blend.x);
    return lerp(lo,hi,blend.y);
}
struct AirResponse {float3 transmittance,radiance;};
AirResponse airTrace(SKY_IMAGE data,SKY_FILTER state,AirModel a,float3 view,float limit,
                     float pixelAngle,bool sky) {
    const float invPi=.31830988618;
    float h=airEye(a), radius=a.radius+h;
    float3 sun=frame.direction.xyz;
    float c=clamp(dot(view,sun),-1.,1.);
    float phaseR=.1875*invPi*(1.+c*c);
    float gg=a.g*a.g;
    float k=max(.00001,1.+gg-2.*a.g*c);
    float phaseM=phaseR*2.*(1.-gg)/((2.+gg)*k*sqrt(k));
    float d=h*(2.*a.radius+h);
    float p=radius*view.y;
    float q=(a.top-h)*(2.*a.radius+h+a.top);
    float root=sqrt(max(0.,p*p+q));
    bool hitsGround=view.y<airHorizon(a.radius,h);
    float farT=p>0?q/max(.000001,root+p):root-p;
    float nearT=d/max(.000001,-p+sqrt(max(0.,p*p-d)));
    float distance=sky?(hitsGround?nearT:farT):min(limit,farT);
    uint maxSteps=clamp(uint(airSettings().y),1u,128u);
    uint count=sky?maxSteps:min(maxSteps,1u+uint(min(127.,distance*2.)));
    float3 trans=1., radiance=0.;
    float previous=0.;
    [loop] for(uint j=0;j<count;++j) {
        float s=float(j+1u)/float(count);
        float end=distance*s*s;
        float dt=end-previous;
        float t=previous+.5*dt;
        previous=end;
        float z=airHeight(a.radius,d+t*(2.*p+t));
        float mus=(radius*sun.y+t*c)/(a.radius+z);
        float v=sqrt(saturate(z/a.top));
        float3 beam=airSun(data,state,a,z,mus,v);
        float3 ambient=airAmbient(data,state,mus,(p+t)/(a.radius+z),c,v);
        float3 gas=a.molecular*exp(z*a.airScale);
        float haze=a.dust*exp(z*a.dustScale);
        float3 scatter=gas*(phaseR*beam+ambient)+haze*a.albedo*(phaseM*beam+ambient);
        float3 extinction=gas+haze+a.ozone*saturate(1.-abs(z-a.ozoneCentre)/a.ozoneWidth);
        float3 tau=extinction*dt;
        float3 segment=exp(-tau);
        // Use the series for short segments. 1-exp(-tau) loses precision
        // close to the camera or in the thin upper layers.
        float3 integral=select(tau<.002,dt*(1.-tau*.5+tau*tau/6.),
                               (1.-segment)/max(extinction,float3(1.e-20)));
        radiance+=trans*scatter*integral;
        trans*=segment;
    }
    if(sky) {
        if(hitsGround) {
            float mus=(radius*sun.y+distance*c)/a.radius;
            float3 beam=airSun(data,state,a,0.,mus,0.);
            float3 ambient=airRead(data,state,float2(6.+airMultipleX(mus),0.));
            radiance+=trans*a.ground*invPi*(ambient+saturate(mus)*beam);
        } else {
            // Integrate an antialiased disk in angular space. The atmospheric
            // halo remains independent of the apparent radius in pixels.
            float halfPixel=max(.000001,.5*pixelAngle);
            float disk=1.-smoothstep(a.solarRadius-halfPixel,a.solarRadius+halfPixel,length(view-sun));
            radiance+=trans*(disk*invPi/(a.solarRadius*a.solarRadius));
        }
    }
    AirResponse result;
    result.radiance=frame.radiance.xyz*radiance;
    result.transmittance=trans;
    return result;
}

float3 atmosphereSurface(SKY_IMAGE data,SKY_FILTER state,float3 position,float3 light) {
    float3 delta=position-frame.eyeTime.xyz;
    float d=length(delta);
    if(d<=.000001) return light;
    AirResponse response=airTrace(data,state,airModel(data),delta/d,d*.001,0.,false);
    return response.transmittance*light+response.radiance;
}

float3 atmosphereSky(SKY_IMAGE data,SKY_FILTER state,float2 pixel) {
    // Intersect the two projective planes through this pixel. Only x,y,w
    // enter the ray. Reversed depth and temporal lens shift are supported.
    float2 ndc=pixel*frame.screen.zw*float2(2.,-2.)+float2(-1.,1.);
    float3 w=float3(frame.vp.x.w,frame.vp.y.w,frame.vp.z.w);
    float3 a=float3(frame.vp.x.x,frame.vp.y.x,frame.vp.z.x)-ndc.x*w;
    float3 b=float3(frame.vp.x.y,frame.vp.y.y,frame.vp.z.y)-ndc.y*w;
    float3 ray=normalize(cross(b,a));
    ray=dot(ray,w)<0?-ray:ray;
    float heightInv=frame.finishBloom.w>=4. ? 1./frame.reserved[2].w : frame.screen.w;
    float pixelAngle=2.*heightInv/max(.000001,length(b));
    return airTrace(data,state,airModel(data),ray,0.,pixelAngle,true).radiance;
}
#undef SKY_IMAGE
#undef SKY_FILTER
