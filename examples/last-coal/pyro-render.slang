#include "engine/device/shaders/emission.slang"
#include "engine/device/shaders/medium.slang"

// Volume layout shared by the solver and all consuming views. Air outside
// the domain is transparent. Query in units of cell centres.
struct FlameGrid {
    float4 grid, origin, control;
    float4 logs[6];
    float4 options;
};

int index3(int3 p, int3 dim) {
    return p.x + dim.x*(p.y + dim.y*p.z);
}

float4 sampleField(StructuredBuffer<float4> cells, float3 q, int3 dim, int start=0) {
    int3 p = clamp(int3(floor(q)), int3(0), dim-2);
    float3 f = saturate(q-float3(p));
    int i = start+index3(p,dim);
    int dy=dim.x, dz=dim.x*dim.y;
    return lerp(
        lerp(lerp(cells[i],cells[i+1],f.x),lerp(cells[i+dy],cells[i+dy+1],f.x),f.y),
        lerp(lerp(cells[i+dz],cells[i+dz+1],f.x),lerp(cells[i+dy+dz],cells[i+dy+dz+1],f.x),f.y),
        f.z);
}

float2 fieldInterval(float3 eye,float3 dir, FlameGrid g, float endDistance) {
    float3 lo=g.origin.xyz-eye;
    float3 inv = 1. / select(abs(dir)<1.e-7,float3(1.e-7),dir);
    float3 a=lo*inv,b=(lo+g.grid.xyz*g.grid.w)*inv;
    float3 start=min(a,b), stop=max(a,b);
    return float2(max(max(start.x,start.y),max(start.z,0.)),
                  min(min(stop.x,stop.y),min(stop.z,endDistance)));
}

// Approximate chromaticities for incandescent soot at rising temperatures.
// Heat and reaction progress are normalized artistic fields, not kelvin.
float3 sootColor(float heat) {
    float h = saturate(heat);
    float3 low = lerp(float3(1,.018,.0005),float3(1,.155,.009),smoothstep(.2,.62,h));
    return lerp(low,float3(1,.456,.092),smoothstep(.55,1.08,h));
}

float4 fireAndSmoke(float4 field,float stepMetres,float3 incident,bool sourceReady) {
    const float h=field.y, burn=field.w;
    float hot = smoothstep(.18,.72,h);
    float density = max(0.,field.z);
    // Preserve the hotter, thinner reaction front around a fuel-rich
    // core. Incandescent products remain luminous on its lean side.
    float shell=exp(-pow(abs((field.x-.044)*15.5),2.));
    float lean=smoothstep(.002,.047,burn);
    float reaction=hot*(burn+.22*h*h)*(.31+1.15*shell*lean);
    float3 emission=sootColor(h)*(reaction*(10.+90.*h*h));
    float sigma = density*10.5 + 1.5*burn;
    float3 scatter = sourceReady ? incident : incident*density*5.7;
    return emittingSegment(emission+scatter, sigma, stepMetres);
}

// Sample oblique folds at scales the ray steps can resolve. The signed
// tracer and face flow bend the folds. Zero velocity pins the contact.
float3 foldFlame(float3 p, float t, float4 flow, float h, float loft) {
    float3 q=float3(31.*p.x+19.*p.z, 21.*p.y-17.*t, 33.*p.z-22.*p.x);
    q+=float3(.75,-.42,.51)*flow.w+flow.xyz*.47;
    float3 roll=sin(q.zxy+sin(q.yzx*1.63));
    float3 tip=sin(q*2.83+.68*q.zxy+roll+.68*sin(q.yzx*3.93));
    float3 fine=sin(q.zxy*4.85-q.yzx*1.16+tip*.71);
    float amount=saturate(length(flow.xyz)*1.4);
    float3 folds=amount*(roll*.62+tip*.28+fine*.084)*min(.016/h,1.8);

    // A broad lateral roll travels with the slower rising smoke. Cross
    // shear first in X then in Z so a crest can curl around its flank.
    // Keep this motion alive where the solver loses flow at its boundary.
    float2 rise=p.y*float2(9.4,7.3)-t*float2(5.96,4.52);
    float sway=sin(rise.x+3.1*p.z+.54*flow.w);
    float sweep=sin(rise.y-4.3*p.x+.84*sway);
    float3 billow=sin(float3(14.*p.z+rise.y,13.*p.x-11.*p.z,
                             17.*p.x+rise.x)+roll*.54+flow.w);
    float3 drift=float3(.064*sway,0.,.057*sweep)+.022*billow;
    return folds+loft*(drift-.018*flow.xyz)/h;
}

float4 integrateFire(FlameGrid g,StructuredBuffer<float4> field,StructuredBuffer<float4> flow,
                     StructuredBuffer<float4> lighting,
                     float3 eye,float3 direction,float limit,float phase,float radiantHeat,bool scatter) {
    float2 hit=fieldInterval(eye,direction,g,limit);
    float4 transfer=float4(0,0,0,1);
    if (hit.y<=hit.x) return transfer;
    float span=hit.y-hit.x;
    int steps=clamp(int(ceil(span/(g.grid.w*.54))),1,360);
    float ds=span/float(steps);
    float3 step=direction*ds;
    float3 pos=eye+direction*hit.x+step*phase;
    int3 shadows=(int3(g.grid.xyz)+1)/2;
    [loop] for (int i=0; i<steps; ++i) {
        float3 q=(pos-g.origin.xyz)/g.grid.w;
        float4 velocity=sampleField(flow,q-.5,int3(g.grid.xyz));
        float loft=smoothstep(.18,.48,q.y/g.grid.y);
        float3 offset=foldFlame(pos-g.origin.xyz,g.control.x,velocity,g.grid.w,loft);
        float3 donor=q+offset;
        float4 v=sampleField(field,donor-.5,int3(g.grid.xyz));
        float edgeHeat=smoothstep(.22,.85,v.y);
        float inside=smoothstep(.05,.4,v.x);
        v.yw*=lerp(.42,1.11,edgeHeat)*(1.-.64*inside);
        v.yw*=.7+.3*smoothstep(.01,.19,v.w+max(0.,velocity.w)*.25);
        // Keep the rise and breakup of smoke tied to transported soot.
        // Suppress thin haze, preserving denser folds under blue skylight.
        float suspended=saturate(v.z*4.);
        // Thin out cooler eddies on the lee side. Use velocity rather
        // than the absolute displacement to avoid darkening an entire roll.
        float erosion=smoothstep(.08,.92,.44+velocity.w*.9+
                                  dot(velocity.xyz,float3(.64,.13,-.53)));
        v.z*=lerp(.05,1.42,smoothstep(.015,.39,suspended))*(.21+1.23*erosion);
        // Move the outflow taper with the folds. A second, wider guard
        // only fades contributions that would leave the actual ray box.
        float3 relative=2.*donor/g.grid.xyz-1.;
        float top=max(0.,relative.y);
        float outer=dot(relative.xz,relative.xz)+.78*top*top*top;
        v.z*=1.-smoothstep(.24,.91,outer);
        float3 edge=min(q,g.grid.xyz-q);
        v*=smoothstep(0.,6.+7.*loft,min(min(edge.x,edge.y),edge.z));
        if (v.y+v.z+v.w>.001) {
            float3 delta=pos-(g.origin.xyz+g.grid.xyz*g.grid.w*float3(.5,.16,.5));
            float3 skylight=float3(.084,.124,.168);
            float3 sunRay=normalize(float3(-.72,.55,-.84));
            // Shadow fields vary more slowly than the reaction front.
            // Reconstruct optical depth before applying Beer attenuation.
            float2 depth=0.;
            if(v.z>.006 || (scatter && v.z>0.)) depth=sampleField(lighting,donor*.5-.5,shadows,6).xy;
            float alignment=dot(-direction,-sunRay);
            float3 light;
            if(scatter) {
                // The shadow cache sums three density samples four cells
                // apart. Convert them to optical thickness before transport.
                float2 tau=depth*(4.*g.grid.w*10.5);
                float sigma=max(0.,v.z)*10.5;
                float albedo=5.7/10.5;
                float3 toBed=-delta*rsqrt(max(1.e-10,dot(delta,delta)));
                float3 bed=float3(1.,.28,.074)*(.009*radiantHeat/(.011+dot(delta,delta)));
                // Split the sky into a diffuse dome and a directional lobe.
                // The bed radiates over a wider angle as the eye approaches.
                float sphere=12.5663706;
                float gBed=.46*smoothstep(0.,.04,dot(delta,delta));
                light=skylight*(.38*sigma*albedo*exp(-tau.x))
                    +singleScatter(skylight*(.62*sphere),tau.x,sigma,albedo,alignment,.55)
                    +singleScatter(bed*sphere,tau.y,sigma,albedo,dot(direction,toBed),gBed);
            } else {
                float forwardScatter=.36/pow(max(.18,1.25-alignment),1.5);
                light=skylight*exp(-depth.x*.74)*(.42+forwardScatter)
                    +float3(1.,.28,.074)*exp(-depth.y*.8)*(.009*radiantHeat/(.011+dot(delta,delta)));
            }
            transfer=accumulateSegment(transfer,fireAndSmoke(v,ds,light,scatter));
            if (transfer.w<.002) break;
        }
        pos+=step;
    }
    return transfer;
}
