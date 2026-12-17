// Optional participating media kernels. Metres, normalised rays and
// unexposed linear RGB. No history is reused by these functions.
struct VolumeMedium {
    float extinction;
    float3 albedo;
    float asymmetry;
};
struct VolumeRay {
    float3 eye,view;
    float distance;
};
struct VolumeSource {
    float3 position,candela;
    float radius;
};
float volumePhase(float g,float c) {
    float k=max(1.e-10,1.+g*g-2.*g*clamp(c,-1.,1.));
    return .079577471546*(1.-g*g)/(k*sqrt(k));
}
// .xyz is emitted plus scattered radiance, .w is transmission.
// Apply a source function once per interval, never per channel of visibility.
float4 volumeSegment(float sigma,float lengthM,float3 source) {
    float t=sigma*lengthM;
    float trans=exp(-t);
    float loss=t<.002?t*(1.-.5*t+t*t/6.):1.-trans;
    return float4(loss*source,trans);
}
float4 volumeCompose(float4 front,float4 back) {
    return float4(front.xyz+front.w*back.xyz,front.w*back.w);
}
// Clip against one inward world-space half-space. Iterate over all planes
// of one convex region or over both shoulders of a shadow transition.
float2 volumeClip(float2 segment,VolumeRay ray,float4 plane) {
    float a=dot(plane.xyz,ray.eye)+plane.w;
    float b=dot(plane.xyz,ray.view);
    if(b==0.)return a<0.?float2(0.):segment;
    float t=-a/b;
    return b>0.?float2(max(t,segment.x),segment.y):float2(segment.x,min(t,segment.y));
}
// Homogeneous camera and source paths. Integrate only the intersections
// between visible regions and the existing depth slices. Disjoint regions
// sum linearly. Apply the full path transmission separately, exactly once.
float3 volumePoint(VolumeRay ray,VolumeMedium m,VolumeSource light,float2 lit,uint count) {
    if(!any(light.candela>0.)||lit.y<=lit.x||ray.distance<=0.||m.extinction<=0.)return 0.;
    count=clamp(count,1u,1024u);
    float dx=ray.distance/float(count);
    uint begin=uint(clamp(floor(lit.x/dx),0.,float(count)));
    uint end=uint(clamp(ceil(lit.y/dx),0.,float(count)));
    float3 sum=0.;
    [loop] for(uint j=begin;j<end;++j) {
        float a=max(float(j)*dx,lit.x);
        float b=min(float(j+1)*dx,lit.y);
        float3 delta=light.position-ray.eye-ray.view*(.5*(a+b));
        float r2=max(1.e-10,dot(delta,delta));
        float r=sqrt(r2);
        float phase=volumePhase(m.asymmetry,dot(ray.view,delta)/r);
        float power=phase*exp(-m.extinction*(r+a))/max(light.radius*light.radius,r2);
        sum+=volumeSegment(m.extinction,max(0.,b-a),m.albedo*light.candela*power).xyz;
    }
    return sum;
}

struct DensityGrid {
    uint3 cells;
    float3 origin,spacing;
};
uint volumeIndex(uint3 p,uint3 n){return p.x+n.x*(p.y+n.y*p.z);}
float volumeDensity(StructuredBuffer<float> nodes,DensityGrid grid,float3 p,uint3 cell) {
    float3 w=saturate(p-float3(cell));
    uint3 n=grid.cells+1;
    uint a=volumeIndex(cell,n),b=a+n.x,c=a+n.x*n.y,d=c+n.x;
    return lerp(lerp(lerp(nodes[a],nodes[a+1],w.x),lerp(nodes[b],nodes[b+1],w.x),w.y),
                lerp(lerp(nodes[c],nodes[c+1],w.x),lerp(nodes[d],nodes[d+1],w.x),w.y),w.z);
}
float2 volumeInside(VolumeRay ray,DensityGrid grid) {
    float2 s=float2(0.,ray.distance);
    [unroll] for(uint i=0;i<3;i++) {
        float3 n=0.;
        n[i]=1.;
        s=volumeClip(s,ray,float4(n,-grid.origin[i]));
        s=volumeClip(s,ray,float4(-n,grid.origin[i]+grid.spacing[i]*float(grid.cells[i])));
    }
    return s;
}
uint3 volumeCell(float3 local,DensityGrid grid) {
    return uint3(clamp(floor(local),float3(0.),float3(grid.cells-1)));
}
float volumeOpticalDepth(StructuredBuffer<float> nodes,DensityGrid grid,float3 position,
                         float3 toward,uint count,float extinction) {
    VolumeRay ray;
    ray.eye=position;
    ray.view=toward;
    ray.distance=length(float3(grid.cells)*grid.spacing);
    float distance=max(0.,volumeInside(ray,grid).y);
    float ds=distance/float(count);
    float sum=0.;
    [loop] for(uint j=0;j<count;++j) {
        float3 p=((position-grid.origin)+toward*((float(j)+.5)*ds))/grid.spacing;
        sum+=volumeDensity(nodes,grid,p,volumeCell(p,grid));
    }
    return sum*ds*extinction;
}
// Conservative empty-space skipping preserves the original sample positions.
// Only fully empty cells are bypassed. Leave at least one sample before the
// next boundary so a rounded cell crossing cannot erase a nonempty interval.

// The optional offline field stores density-weighted source coefficients.
// Zero nodes contribute zero. Recover the local source after interpolation,
// and evaluate the harmonic expansion using the camera ray, not sun angle.
#ifdef VOLUME_MULTIPLE
float3 volumeDiffuse(StructuredBuffer<float4> moments,DensityGrid grid,float3 p,uint3 cell,float3 ray) {
    float3 w=saturate(p-float3(cell));
    uint3 n=grid.cells+1;
    uint a=volumeIndex(cell,n),b=a+n.x,c=a+n.x*n.y,d=c+n.x;
    const float l1=1.732050808,l2=3.872983346;
    float terms[9]={1.,l1*ray.x,l1*ray.y,l1*ray.z,
       l2*ray.x*ray.y,l2*ray.x*ray.z,l2*ray.y*ray.z,
       .5*l2*(ray.x*ray.x-ray.y*ray.y),1.118033989*(3.*ray.z*ray.z-1.)};
    float3 sum=0.;
    [unroll] for(uint j=0;j<9;++j) {
        float3 lo=lerp(lerp(moments[9*a+j].xyz,moments[9*(a+1)+j].xyz,w.x),
                       lerp(moments[9*b+j].xyz,moments[9*(b+1)+j].xyz,w.x),w.y);
        float3 hi=lerp(lerp(moments[9*c+j].xyz,moments[9*(c+1)+j].xyz,w.x),
                       lerp(moments[9*d+j].xyz,moments[9*(d+1)+j].xyz,w.x),w.y);
        sum+=terms[j]*lerp(lo,hi,w.z);
    }
    return max(0.,sum);
}
#endif

struct VolumeResult {
    float4 transfer;
    uint fetches,occupied;
};
VolumeResult volumeMarch(StructuredBuffer<float> nodes,StructuredBuffer<float> majorants,

#ifdef VOLUME_MULTIPLE
                         StructuredBuffer<float4> moments, bool multiple,
#endif
                         DensityGrid grid,VolumeRay ray,VolumeMedium m,float3 toward,
                         float3 irradiance,uint count,uint lightCount,bool accelerate) {
    VolumeResult result;
    result.transfer=float4(0.,0.,0.,1.);
    result.fetches=result.occupied=0;
    float2 interval=volumeInside(ray,grid);
    if(interval.y<=interval.x||m.extinction==0.)return result;
    count=clamp(count,1u,4096u);
    lightCount=clamp(lightCount,1u,1024u);
    float ds=(interval.y-interval.x)/float(count);
    float3 dv=ray.view/grid.spacing;
    float3 start=(ray.eye-grid.origin)/grid.spacing;
    float3 source=m.albedo*irradiance*volumePhase(m.asymmetry,dot(ray.view,toward));
    [loop] for(uint i=0;i<count;) {
        float t=interval.x+(float(i)+.5)*ds;
        float3 p=start+dv*t;
        uint3 cell=volumeCell(p,grid);
        if(accelerate&&majorants[volumeIndex(cell,grid.cells)]==0.) {
            float3 face=float3(cell)+select(dv>0.,float3(1.),float3(0.));
            float3 delta=select(dv==0.,float3(1.e30),(face-p)/select(dv==0.,float3(1.),dv));
            float exitDistance=min(delta.x,min(delta.y,delta.z));
            i+=uint(clamp(floor(exitDistance/ds)-1.,1.,float(count)));
            continue;
        }
        result.fetches++;
        float density=volumeDensity(nodes,grid,p,cell);
        i++;
        if(density<=0.)continue;
        result.occupied++;
        float tau=volumeOpticalDepth(nodes,grid,ray.eye+ray.view*t,toward,lightCount,m.extinction);
        float3 illumination=source*exp(-tau);
#ifdef VOLUME_MULTIPLE
        if(multiple)illumination+=irradiance*(volumeDiffuse(moments,grid,p,cell,ray.view)/density);
#endif
        float4 transfer=volumeSegment(m.extinction*density,ds,illumination);
        result.transfer=volumeCompose(result.transfer,transfer);
    }
    return result;
}
