// SPDX-License-Identifier: MIT
// Shared address calculation for the capture, propagation and camera passes.
// Each cell belongs to exactly one face. Never filter through to its opposite.
#ifdef DIFFUSE_CAPTURE
#define GRID diffuseData
#else
#define GRID lightSet
#endif
uint gridShape(uint base,uint id) { return base+36u+48u*id; }
// Slots are sorted by source draw. Never use a sparse draw ID as an offset.
uint gridSlot(uint base,uint source) {
    uint count=GRID[base];
    if((GRID[base+10u]&1u)!=0u) return source<count?source:65534u;
    uint lo=0u,hi=count;
    [loop] while(lo<hi) {
        uint mid=(lo+hi)/2u;
        uint id=GRID[gridShape(base,mid)+30u];
        if(id==source) return mid;
        if(id<source) lo=mid+1u;
        else hi=mid;
    }
    return 65534u;
}
uint gridCell(uint base,uint cell) { return GRID[base+5u]+16u*cell; }
float3 gridRGB(uint at) { return asfloat(uint3(GRID[at],GRID[at+1u],GRID[at+2u])); }
float4 gridVector(uint at) { return float4(gridRGB(at),asfloat(GRID[at+3u])); }
struct SurfaceBound {
    float4 centre,x,y,z;
    float3 local(float3 r) { return float3(dot(r,x.xyz),dot(r,y.xyz),dot(r,z.xyz)); }
    float3 radii() { return float3(x.w,y.w,z.w); }
    float3 world(float3 r) { return x.xyz*r.x+y.xyz*r.y+z.xyz*r.z; }
};
SurfaceBound gridBound(uint at) {
    SurfaceBound b;
    b.centre=gridVector(at);
    b.x=gridVector(at+4u);
    b.y=gridVector(at+8u);
    b.z=gridVector(at+12u);
    return b;
}
uint gridFace(float3 n) {
    float3 a=abs(n);
    uint k=a.x>=max(a.y,a.z)?0u:(a.y>=a.z?1u:2u);
    return 2u*k+(n[k]<0.?1u:0u);
}
uint2 gridSize(uint info) { return uint2((info>>16u)&255u,info>>24u); }
float2 gridUV(float3 r,uint face) {
    uint k=face/2u;
    return saturate(.5+.5*float2(r[(k+1u)%3u],r[(k+2u)%3u]));
}
float3 areaReturn(float3 emission,float3 n,float3 target,float projected,float area) {
    float radius=sqrt(area*.31830988618);
    float d2=max(dot(target,target),.00001);
    float weight=saturate(projected*rsqrt(d2));
    // Integrate the clamped cosine across the horizon of the finite source.
    // The projected width tends to zero when the emitter is seen edge on.
    float cosine=dot(n,target)*rsqrt(d2);
    float width=max(.00001,radius*rsqrt(d2)*sqrt(saturate(1.-cosine*cosine)));
    float horizon=abs(cosine)<width?(cosine+width)*(cosine+width)/max(4.*width,.00001):max(0.,cosine);
    return emission*weight*horizon*area/(3.14159265*d2+area);
}
#ifndef DIFFUSE_CAPTURE
// For a closed box the silhouette is the intersection of angular intervals in
// three coordinate planes. Fold the centre into the positive octant, project
// the two silhouette corners onto the emitter plane and keep the tightest
// signed clearance. A distant occluder makes a softer edge at the receiver.
float boxClearance(float3 centre,float3 r,float3 ray,float radius) {
    float3 d=ray*select(centre<0.,float3(-1.),float3(1.));
    float3 lo=abs(centre)-r,hi=abs(centre)+r;
    if(any(lo>max(d,0.)+radius)) return radius;
    float3 x=select(lo.yzx<0.,lo,hi);
    float3 y=select(lo<0.,lo.yzx,hi.yzx);
    float3 a=(lo.yzx*d-x*d.yzx)*rsqrt(max(x*x+lo.yzx*lo.yzx,1.e-10));
    float3 b=(lo*d.yzx-y*d)*rsqrt(max(y*y+lo*lo,1.e-10));
    float3 edge=select(max(lo,lo.yzx)>0.,max(a,b),float3(-radius));
    return max(edge.x,max(edge.y,edge.z));
}
float3 gridSample(uint at,float3 r,uint face,bool curved,uint channel) {
    uint info=GRID[at+24u+face];
    uint2 size=gridSize(info);
    float2 coord=gridUV(r,face);
    float2 uv=curved?coord*(float2(size)-1.):clamp(coord*float2(size)-.5,0.,float2(size)-1.);
    uint2 lo=uint2(uv),hi=min(lo+1u,size-1u);
    float2 f=frac(uv);
    uint start=gridCell(uint(-frame.bounce.w),info&65535u)+channel;
    uint row0=start+16u*lo.y*size.x,row1=start+16u*hi.y*size.x;
    return lerp(lerp(gridRGB(row0+16u*lo.x),gridRGB(row0+16u*hi.x),f.x),
                lerp(gridRGB(row1+16u*lo.x),gridRGB(row1+16u*hi.x),f.x),f.y);
}

// Keep the reflected contribution. Resolve the visible solid angle of a
// single area light and the near-field visibility at the actual fragment.
// General mesh blockers use the triangle solve instead.
float3 resolveArea(uint base,uint self,float3 p,float3 n,bool curved,float3 reflected) {
    uint emitter=GRID[base+12u];
    if(self==emitter) return reflected;
    uint at=gridShape(base,emitter);
    SurfaceBound source=gridBound(at);
    float3 target=source.centre.xyz-p;
    float3 size=source.radii();
    uint k=GRID[at+19u];
    float side=-dot(target,gridVector(at+4u+4u*k).xyz);
    float4 emission=gridVector(at+20u);
    float area=4.*size[(k+1u)%3u]*size[(k+2u)%3u];
    float radius=sqrt(area*.31830988618);
    float3 mesh=side*emission.w<0.?float3(0.):areaReturn(emission.xyz,n,target,abs(side)-size[k],area);
    uint u=(k+1u)%3u,v=(k+2u)%3u;
    float3 lightU=gridVector(at+4u+4u*u).xyz*size[u];
    float3 lightV=gridVector(at+4u+4u*v).xyz*size[v];
    SurfaceBound receiver=gridBound(gridShape(base,self));
    float visibility=1.,contact=1.,total=1.;
    float3 incoming=0.;
    float occupied=0.;
    [loop] for(uint j=0u;j<GRID[base];++j) {
        if(j==self || j==emitter) continue;
        uint shape=gridShape(base,j);
        SurfaceBound b=gridBound(shape);
        if(b.centre.w==3.) continue;
        float3 o=b.local(b.centre.xyz-p);
        float3 r=b.radii();
        float3 d=b.local(target);
        float clearance=radius;
        if(b.centre.w==2.) {
            float3 q=o/r,v=d/r;
            float t=dot(q,v)/max(dot(v,v),.000001);
            if(t>0. && t<1.) clearance=(length(q-t*v)-1.)*min(r.x,min(r.y,r.z))/t;
            float gap=length(q)-1.;
            contact=min(contact,saturate(gap/.12));
        } else {
            // Only join surfaces sharing the same plane and direction. In
            // particular, do not mix the two sides of a thin wall.
            float3 localNormal=b.local(n);
            float3 gap=abs(o)-r;
            uint face=gridFace(localNormal);
            uint axis=face/2u;
            bool sameSide=abs(localNormal[axis])>.99999 && localNormal[axis]*o[axis]<0.;
            if(sameSide && abs(gap[axis])<.0002) {
                if(!curved && all(gap<.2)) {
                    // A nearby parallel floor can sit behind a thin wall.
                    // Join only if the closest point belongs to both surfaces.
                    float3 border=p+b.world(sign(o)*max(gap,0.));
                    if(all(abs(receiver.local(border-receiver.centre.xyz))<=receiver.radii()+.0002)) {
                        float f=1.-smoothstep(0.,.2,length(max(gap,0.)));
                        reflected+=f*gridSample(shape,-o/r,face,false,9u);
                        total+=f;
                    }
                }
                continue;
            }
            // A plane with the whole emitter on the receiver's side cannot
            // hide the light. The angular test by itself is an infinite line.
            float3 reach=sign(o)*d;
            if(!any(gap>max(float3(0.),reach+abs(b.local(lightU))+abs(b.local(lightV)))))
                clearance=boxClearance(o,r,d,radius);
            // The nearest perpendicular face replaces some of the incident
            // hemisphere with its own outgoing radiance. A white lit blocker
            // can increase this term. Multiplying by visibility loses it.
            if(all(gap<.18) && dot(n,b.centre.xyz-p)+dot(abs(localNormal),r)>.001) {
                float3 dist=max(gap,0.);
                float separation=length(dist);
                float3 nearest=sign(o)*dist;
                uint hit=gridFace(-nearest);
                // Cosine-weighted solid angle of a vertical half-strip of
                // height h is (1 - d / sqrt(d*d + h*h)) / 2. Add only the
                // difference from the sample half a footprint away.
                float h=.18;
                float f=.5*max(0.,.4472135955-separation*rsqrt(separation*separation+h*h));
                f*=1.-abs(localNormal[hit/2u]);
                // A back-facing receiver cannot see a direct sample through
                // its own wall. Use only the filtered reflection at that join.
                // Fade over the angular width of the light. Its centre may
                // cross the tangent plane while part of it is still visible.
                float span=abs(dot(n,lightU))+abs(dot(n,lightV))+.00001;
                float direct=smoothstep(-span,span,dot(n,target));
                float3 outgoing=lerp(gridSample(shape,-o/r,hit,false,9u)*gridRGB(shape+16u),
                                     gridSample(shape,-o/r,hit,false,6u),direct);
                incoming+=f*outgoing;
                occupied+=f;
            }
        }
        visibility=min(visibility,smoothstep(-radius,radius,clearance));
    }
    float3 indirect=reflected/total;
    indirect=indirect*(1.-min(occupied,1.))+incoming/max(1.,occupied);
    return indirect*contact+mesh*visibility;
}

float3 diffuseGrid(uint id,float3 p,float3 n) {
    uint base=uint(-frame.bounce.w);
    id=gridSlot(base,id);
    if(id==65534u) return 0.;
    uint at=gridShape(base,id);
    SurfaceBound b=gridBound(at);
    float3 r=b.local(p-b.centre.xyz)/b.radii();
    float3 localNormal=b.local(n);
    uint face=gridFace(localNormal);
    if((GRID[base+10u]&4u)!=0u) {
        // One representative per direction. Blend incident irradiance as
        // a function of the normal, without hard bands on rounded meshes.
        float3 value=0.;
        [unroll] for(uint k=0u;k<3u;++k) {
            uint other=2u*k+(localNormal[k]<0.?1u:0u);
            uint index=GRID[at+24u+other]&65535u;
            value+=localNormal[k]*localNormal[k]*gridRGB(gridCell(base,index)+9u);
        }
        return value;
    }
    if(b.centre.w==2.) {
        face=gridFace(r);
        r/=max(.0001,abs(r[face/2u]));
    }
    float3 value=gridSample(at,r,face,b.centre.w==2.,9u);
    [branch] if((GRID[base+10u]&2u)!=0u) {
        // Several neighbouring blockers can cover the whole emitter together.
        // Neither the soft silhouette approximation nor a coplanar neighbour
        // may introduce light into a region with no measured transport.
        if(!any(value>0.) && !any(gridSample(at,r,face,b.centre.w==2.,3u)>0.)) return 0.;
        value=resolveArea(base,id,p,n,b.centre.w==2.,value);
    }
    return value;
}
#endif
#undef GRID
