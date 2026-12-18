#include "emission.slang"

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

float4 fireAndSmoke(float4 field,float stepMetres,float3 incident) {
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
    float3 scatter = incident*density*5.7;
    return emittingSegment(emission+scatter, sigma, stepMetres);
}

// Bend detail with the advected tracer, resolving folds below the grid scale.
// The disturbance vanishes near solid boundaries, where a displaced root
// would shine through a piece of wood.
float3 foldFlame(float3 p, float t, float4 flow, float h) {
    float a=length(flow.xyz);
    float3 q=p*float3(43.,23.,41.)-t*float3(1.,18.,-3.);
    q+=float3(.75,-.42,.51)*flow.w+flow.xyz*.47;
    float3 roll=sin(q.zxy+sin(q.yzx*1.83));
    float3 tip=sin(q*3.1+roll+sin(q.yzx*6.7));
    float3 fine=sin(q.zxy*9.+tip*1.4+sin(q*14.));
    float amount=saturate(a*1.4)*smoothstep(-1.5,-.4,flow.w);
    float loft=smoothstep(.52,.98,p.y);
    float3 drift=p*float3(19.,11.,17.)-float3(0.,6.2*t,0.)+flow.xyz*.74;
    float3 billow=sin(drift.yzx+sin(drift.zxy*1.38+flow.w));
    roll+=loft*(billow*1.9+.43*tip);
    return amount*(roll*.62+tip*.32+fine*.068)*min(.016/h,1.8);
}

float4 integrateFire(FlameGrid g,StructuredBuffer<float4> field,StructuredBuffer<float4> flow,
                     StructuredBuffer<float4> lighting,
                     float3 eye,float3 direction,float limit,float phase,float radiantHeat) {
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
        float3 offset=foldFlame(pos,g.control.x,velocity,g.grid.w);
        float4 v=sampleField(field,q-.5+offset,int3(g.grid.xyz));
        float edgeHeat=smoothstep(.22,.85,v.y);
        float inside=smoothstep(.05,.4,v.x);
        v.yw*=lerp(.42,1.11,edgeHeat)*(1.-.64*inside);
        v.yw*=.7+.3*smoothstep(.01,.19,v.w+max(0.,velocity.w)*.25);
        // Keep the rise and breakup of smoke tied to transported soot.
        // Suppress thin haze, preserving denser folds under blue skylight.
        float suspended=saturate(v.z*4.);
        float erosion=smoothstep(.17,.95,.45+velocity.w*.83+offset.x*.32+offset.y*.22);
        v.z*=lerp(.05,1.42,smoothstep(.015,.39,suspended))*(.23+1.3*erosion);
        // Keep the edge of the local simulation out of the plume silhouette.
        float3 relative=2.*q/g.grid.xyz-1.;
        float outer=dot(relative.xz,relative.xz)+.78*pow(max(0.,relative.y),3.);
        v.z*=1.-smoothstep(.42,.93,outer);
        float3 edge=min(q,g.grid.xyz-q);
        v*=smoothstep(0.,6.,min(min(edge.x,edge.y),edge.z));
        if (v.y+v.z+v.w>.001) {
            float3 delta=pos-(g.origin.xyz+g.grid.xyz*g.grid.w*float3(.5,.16,.5));
            float3 skylight=float3(.084,.124,.168);
            float3 sunRay=normalize(float3(-.72,.55,-.84));
            // Shadow fields vary more slowly than the reaction front.
            // Reconstruct optical depth before applying Beer attenuation.
            float2 depth=0.;
            if(v.z>.006) depth=sampleField(lighting,q*.5-.5,shadows,6).xy;
            float alignment=dot(-direction,-sunRay);
            float forwardScatter=.36/pow(max(.18,1.25-alignment),1.5);
            float3 light=skylight*exp(-depth.x*.74)*(.42+forwardScatter)
                +float3(1.,.28,.074)*exp(-depth.y*.8)*(.009*radiantHeat/(.011+dot(delta,delta)));
            transfer=accumulateSegment(transfer,fireAndSmoke(v,ds,light));
            if (transfer.w<.002) break;
        }
        pos+=step;
    }
    return transfer;
}
